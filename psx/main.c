/*
 * OpenGW for PlayStation: main loop, game modes and HUD.
 *
 * Controls (DualShock in analog mode, or digital pad):
 *   Left stick / D-pad          move
 *   Right stick / face buttons  fire (triangle=up, cross=down, square=left,
 *                               circle=right, combine for diagonals)
 *   R1 or L1                    bomb
 *   START                       start, pause
 *   SELECT                      performance readout; quit, while paused
 *
 * Debug keys (hold L2):
 *   L2 + R2        invincible on/off
 *   L2 + triangle  spawn index +4 (harder enemies, bigger waves)
 *   L2 + circle    spawn a snake, a black hole and a repulsor nearby
 *   L2 + SELECT    grid glow on/off
 *   L2 + L1        grid passes per frame (1-4)
 *   L2 + square    3D view on/off (on at start)
 *
 * Licence: GPL-3.0, same as OpenGW.
 */
#include <stdio.h>
#include "game.h"

int      game_mode;
int      demo;
uint32_t frame_count;

/* Read by tools/game_test.lua straight from emulator RAM: keep the layout
 * in step with that script. */
struct {
	uint32_t magic;
	int32_t frame, cpu, gpu, update, grid, draw;
	int32_t enemies, particles, lines, index, dropped, score, lives, player_state, mode;
	int32_t weapon, bullets, ticks;
} perf_stats = { .magic = 0x4f47574f };   /* "OGWO" */

static int game_over_timer;
static int show_perf;
static int debug_used;   /* this game doesn't count for the high scores */

#define CAM_MARGIN 12

void game_over(void)
{
	if (demo) {
		title_start();
		return;
	}
	game_mode = GAME_OVER;
	game_over_timer = 0;
	sound_stop_loops();
	sound_play(SFX_PLAYER_DEAD);
	music_play(TRACK_MENU);
}

void new_game(int as_demo)
{
	particles_clear();
	enemies_clear();
	player_new_game();
	spawner_init();
	for (uint32_t i = frame_count & 63; i; i--)
		rnd();             /* a different game each time */
	debug_used = 0;
	demo = as_demo;
	sound_stop_loops();
	sound_mute = as_demo;
	game_mode = GAME_PLAYING;
	if (as_demo) {
		player.invincible = 0;
		player.lives = 1;
		player.weapon = rnd() % 3;
		spawner_debug_advance(2 + rnd() % 5);
	} else {
		music_play(TRACK_GAME);
	}
}

/* What comes after "game over": initials for a high score, or the title. */
static int score_counts(void)
{
	return !debug_used && scores_qualifies(player.score);
}

/* ------------------------------------------------------------------------ */
/* HUD                                                                      */

enum { ST_FRAME_START, ST_UPDATE, ST_GRID, ST_DRAW, ST_COUNT };
static int stage_t[ST_COUNT];
static int avg_stage[ST_COUNT], avg_cpu, avg_gpu;   /* scanlines, 24.8 */

static int pct(int avg) { return ((avg >> 8) * 100) / LINES_PER_FRAME; }

static void hud_status(void)
{
	char text[64];

	/* Formatting is slow: only redo the score line when something changed. */
	static char score_text[40], status_text[40];
	static int last_score = -1, last_mult, last_lives, last_bombs;
	if (player.score != last_score || player.multiplier != last_mult) {
		last_score = player.score;
		last_mult  = player.multiplier;
		snprintf(score_text, sizeof(score_text), "SCORE %d  X%d", last_score, last_mult);
	}
	if (player.lives != last_lives || player.bombs != last_bombs || !status_text[0]) {
		last_lives = player.lives;
		last_bombs = player.bombs;
		snprintf(status_text, sizeof(status_text), "LIVES %d  BOMBS %d", last_lives, last_bombs);
	}
	gfx_text(8, 8, score_text);
	gfx_text(SCREEN_W - 8 - 8 * 17, 8, status_text);

	/* A DualShock starts in digital mode, with no sticks: say how to aim. */
	if (input_digital && game_mode == GAME_PLAYING && !demo)
		gfx_text(SCREEN_W / 2 - 4 * 39, SCREEN_H - 16, "FIRE WITH FACE BUTTONS, OR PRESS ANALOG");
	if (game_mode == GAME_PAUSED) {
		gfx_text(SCREEN_W / 2 - 24, SCREEN_H / 2 - 48, "PAUSED");
		gfx_text(SCREEN_W / 2 - 4 * 30, SCREEN_H / 2 + 40, "START: CONTINUE   SELECT: QUIT");
	}

	if (game_mode == GAME_OVER) {
		gfx_text(SCREEN_W / 2 - 36, SCREEN_H / 2 - 20, "GAME OVER");
		if (debug_used)
			snprintf(text, sizeof(text), "DEBUG KEYS USED: NOT A HIGH SCORE");
		else
			snprintf(text, sizeof(text), "HIGH SCORE %d", imax(scores[0].score, player.score));
		gfx_text(SCREEN_W / 2 - 4 * (int) __builtin_strlen(text), SCREEN_H / 2, text);
		if (game_over_timer > 60 && (game_over_timer & 32))
			gfx_text(SCREEN_W / 2 - 44, SCREEN_H / 2 + 20, "PRESS START");
	}
}

static void hud_draw(void)
{
	if (game_mode < GAME_TITLE)
		hud_status();
	if (game_mode == GAME_ENTRY)
		entry_draw();
	else if (game_mode == GAME_TITLE || demo)
		title_draw();

	for (int i = 0; i < ST_COUNT; i++)
		avg_stage[i] += ((stage_t[i] << 8) - avg_stage[i]) >> 4;
	avg_cpu += ((t_cpu << 8) - avg_cpu) >> 4;
	avg_gpu += ((t_gpu << 8) - avg_gpu) >> 4;

	if (!show_perf)
		return;

	/* Formatting is slow, so refresh the numbers every 8 frames. */
	static char perf[256];
	static int drawn;   /* not frame_count, which can go up in twos */
	if ((drawn++ & 7) == 0) {
		snprintf(perf, sizeof(perf),
		         "CPU %d%%  FRAME %d%%\n"
		         "UPD %d GRID %d DRAW %d\n"
		         "ENEMIES %d  LINES %d\n"
		         "PARTICLES %d  BULLETS %d\n"
		         "INDEX %d  PASSES %d  GLOW %s\n"
		         "%d FPS  DROPPED %d%s%s",
		         pct(avg_cpu), pct(avg_gpu),
		         pct(avg_stage[ST_UPDATE]), pct(avg_stage[ST_GRID]), pct(avg_stage[ST_DRAW]),
		         enemies_active_total(), gfx_lines, particles_alive, bullets_alive,
		         spawner_index(), grid_passes, !grid_glow ? "OFF" : shed_load ? "SHED" : "ON",
		         60 / game_ticks, frames_dropped, gfx_prims_dropped ? "  PRIMBUF FULL" : "",
		         player.invincible ? "  INVINCIBLE" : "");
	}
	gfx_text(8, 24, perf);
}

/* ------------------------------------------------------------------------ */

static void handle_buttons(const Input *in)
{
	if (game_mode >= GAME_TITLE || demo)
		return;            /* title.c has the buttons */

	if (in->held & PAD_L2) {
		if (in->pressed & (PAD_R2 | PAD_TRIANGLE | PAD_CIRCLE | PAD_CROSS))
			debug_used = 1;
		if (in->pressed & PAD_R2)       player.invincible ^= 1;
		if (in->pressed & PAD_TRIANGLE) spawner_debug_advance(4);
		if (in->pressed & PAD_CIRCLE)   enemies_debug_spawn_specials();
		if (in->pressed & PAD_SELECT)   grid_glow ^= 1;
		if (in->pressed & PAD_L1)       grid_passes = (grid_passes % 4) + 1;
		if (in->pressed & PAD_SQUARE)   view_set_3d((view_3d + 2) % 3);   /* tilted, top-down, flat */
		if (in->pressed & PAD_CROSS)    player_debug_next_weapon();
		return;
	}

	if (in->pressed & PAD_SELECT) {
		if (game_mode == GAME_PAUSED) {
			music_duck(0);
			player.state = ST_INACTIVE;
			enemies_clear();
			game_over();
			return;
		}
		show_perf ^= 1;
	}

	if (in->pressed & PAD_START) {
		if (game_mode == GAME_PLAYING) {
			game_mode = GAME_PAUSED;
			sound_stop_loops();
			sound_play(SFX_MENU);
			music_duck(1);
		} else if (game_mode == GAME_PAUSED) {
			game_mode = GAME_PLAYING;
			sound_play(SFX_MENU);
			music_duck(0);
		} else if (game_mode == GAME_OVER && game_over_timer > 60) {
			if (score_counts())
				entry_start(player.score);
			else
				new_game(0);
		}
	}
}

/* Keep the ship in view, and stop short of showing much outside the arena.
 *
 * The tilted view is zoomed in and in perspective, so it sees less of the
 * arena than SCREEN_W x SCREEN_H, least of all near the bottom of the
 * screen. These are the closest its look point gets to each edge, in world
 * pixels: a ship against the wall is then at least 20 pixels in from the
 * sides of the screen, below the score, and above the bottom line of text. */
#define TILT_EDGE_X   100
#define TILT_EDGE_TOP 108
#define TILT_EDGE_BOT 80

static void camera_follow(void)
{
	int x = player.x >> PX_SHIFT, y = player.y >> PX_SHIFT;
	if (view_tilt) {
		x = clampi(x, TILT_EDGE_X, ARENA_WPX - TILT_EDGE_X);
		y = clampi(y, TILT_EDGE_TOP, ARENA_HPX - TILT_EDGE_BOT);
	} else {
		x = clampi(x, SCREEN_W / 2 - CAM_MARGIN, ARENA_WPX + CAM_MARGIN - SCREEN_W / 2);
		y = clampi(y, SCREEN_H / 2 - CAM_MARGIN, ARENA_HPX + CAM_MARGIN - SCREEN_H / 2);
	}
	cam_x = x - SCREEN_W / 2;
	cam_y = y - SCREEN_H / 2;
}

/* One sixtieth of a second of the game. */
static void game_step(const Input *in)
{
	static const Input none;
	Input autopilot;
	frame_count++;
	if (game_mode == GAME_ENTRY || game_mode == GAME_TITLE) {
		if (game_mode == GAME_ENTRY)
			entry_step(in);
		else
			title_step(in);
		return;
	}
	if (demo) {
		if (!demo_step(in))
			return;
		enemies_autopilot(&autopilot);
		in = &autopilot;
	}
	sound_loop(LOOP_NOISE, game_mode == GAME_PLAYING ? SFX_NOISE : -1, ONE);
	if (game_mode == GAME_OVER) {
		in = &none;
		if (++game_over_timer >= 10 * 60 || (game_over_timer >= 150 && score_counts())) {
			if (score_counts())
				entry_start(player.score);
			else
				title_start();
			return;
		}
	}
	player_update(in);
	if (game_mode == GAME_PLAYING)
		spawner_update();
	enemies_update();
	enemies_bullets_collide();
	enemies_player_collide();
	particles_update();
}

int main(int argc, const char **argv)
{
	(void) argc;
	(void) argv;

	gfx_init();
	sound_init();
	music_init();
	InitGeom();
	view_set_3d(VIEW_TILT);   /* L2 + square: top-down, then flat */
	input_init();
	grid_init();
	scores_load();
	title_start();

	for (;;) {
		Input in;
		input_read(&in);
		handle_buttons(&in);
		music_update();

		int t0 = VSync(1), t_grid = 0;
		for (int tick = 0; tick < game_ticks; tick++) {
			sound_update();   /* paused too: effects finish, and the unpause sound can start */
			if (game_mode != GAME_PAUSED) {
				game_step(&in);
				int t = VSync(1);
				grid_update();
				t_grid += VSync(1) - t;
			}
			in.pressed = 0;   /* a press counts once */
		}
		camera_follow();
		view_begin();
		int t1 = VSync(1);
		update_lines = t1 - t0;
		grid_project();
		int t2 = VSync(1);

		grid_draw();
		view_draw_border(game_mode >= GAME_TITLE ? RGB(50, 50, 70) : RGB(200, 200, 255));
		particles_draw();
		enemies_draw();
		player_draw();
		int t3 = VSync(1);

		stage_t[ST_FRAME_START] = t0;
		stage_t[ST_UPDATE] = t1 - t0 - t_grid;
		stage_t[ST_GRID]   = t2 - t1 + t_grid;
		stage_t[ST_DRAW]   = t3 - t2;
		hud_draw();

		perf_stats.frame        = frame_count;
		perf_stats.cpu          = t_cpu;
		perf_stats.gpu          = t_gpu;
		perf_stats.update       = stage_t[ST_UPDATE];
		perf_stats.grid         = stage_t[ST_GRID];
		perf_stats.draw         = stage_t[ST_DRAW];
		perf_stats.enemies      = enemies_active_total();
		perf_stats.particles    = particles_alive;
		perf_stats.lines        = gfx_lines;
		perf_stats.index        = spawner_index();
		perf_stats.dropped      = frames_dropped;
		perf_stats.score        = player.score;
		perf_stats.lives        = player.lives;
		perf_stats.player_state = player.state;
		perf_stats.mode         = game_mode;
		perf_stats.weapon       = player.weapon;
		perf_stats.bullets      = bullets_alive;
		perf_stats.ticks        = game_ticks;

		gfx_flip();
		entry_save();
	}
	return 0;
}
