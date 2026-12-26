/*
 * Title screen, high score table, the demo between them (attract mode), and
 * entering initials.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include <stdio.h>
#include <string.h>
#include "game.h"

/* Attract mode goes round: title, high scores, demo. Times in game steps. */
enum { PAGE_TITLE, PAGE_SCORES };
#define TITLE_TIME  (12 * 60)
#define SCORES_TIME (8 * 60)
#define RESULT_TIME (20 * 60)   /* the table straight after entering a score */
#define DEMO_TIME   (30 * 60)

#define WHITE RGB(128, 128, 128)
#define DIM   RGB(88, 100, 118)

static int page, timer, blink;
static int result;      /* place of the score just entered, or -1 */
static int demo_timer;
static int save_wait;   /* counts down to the card write, so SAVING shows */
static unsigned drift;

/* ------------------------------------------------------------------------ */
/* Behind the text: the arena grid, with the view wandering over it and three
 * wells roaming about, as the PC game's attract mode has. The player's
 * position is only the camera here, but it still sends out light pulses. */

static void background_step(void)
{
	drift++;
	player.state = ST_INACTIVE;
	player.x = ARENA_WF / 2 + isin((drift * 3) & 4095) * 32;
	player.y = ARENA_HF / 2 + isin((drift * 5) & 4095) * 14;
	for (int i = 0; i < 3; i++) {
		int a = drift * (5 + i * 2) + i * 1365;
		grid_push(ARENA_WF / 2 + icos(a & 4095) * (24 + i * 9),
		          ARENA_HF / 2 + isin((a * 2 + i * 700) & 4095) * (16 + i * 4),
		          F(13), i == 1 ? F(.7) : -F(.7));
	}
}

/* ------------------------------------------------------------------------ */
/* Logo: neon block letters in the colours of the PC game's marquee, yellow
 * through red to blue, with the ship in its shield for the O. Letters are on
 * a 10 x 10 grid: an outline (one unbroken loop, plus P's hole) and quads
 * for the inside. */

typedef struct {
	const int8_t *line; uint8_t nline;    /* x, y pairs in halves */
	const int8_t *hole; uint8_t nhole;
	const int8_t (*fill)[8]; uint8_t nfill;
} Glyph;

static const int8_t p_line[] = { 0,0, 20,0, 20,12, 4,12, 4,20, 0,20 };
static const int8_t p_hole[] = { 4,4, 16,4, 16,8, 4,8 };
static const int8_t p_fill[][8] = {
	{ 0,0, 4,0, 0,20, 4,20 }, { 4,0, 20,0, 4,4, 20,4 },
	{ 4,8, 20,8, 4,12, 20,12 }, { 16,4, 20,4, 16,8, 20,8 },
};
static const int8_t e_line[] = { 0,0, 20,0, 20,4, 4,4, 4,8, 16,8, 16,12, 4,12, 4,16, 20,16, 20,20, 0,20 };
static const int8_t e_fill[][8] = {
	{ 0,0, 4,0, 0,20, 4,20 }, { 4,0, 20,0, 4,4, 20,4 },
	{ 4,8, 16,8, 4,12, 16,12 }, { 4,16, 20,16, 4,20, 20,20 },
};
static const int8_t n_line[] = { 0,0, 5,0, 16,13, 16,0, 20,0, 20,20, 15,20, 4,7, 4,20, 0,20 };
static const int8_t n_fill[][8] = {
	{ 0,0, 4,0, 0,20, 4,20 }, { 16,0, 20,0, 16,20, 20,20 },
	{ 5,0, 16,13, 4,7, 15,20 },
};
static const int8_t g_line[] = { 0,0, 20,0, 20,4, 4,4, 4,16, 16,16, 16,12, 11,12, 11,8, 20,8, 20,20, 0,20 };
static const int8_t g_fill[][8] = {
	{ 0,0, 4,0, 0,20, 4,20 }, { 4,0, 20,0, 4,4, 20,4 },
	{ 4,16, 20,16, 4,20, 20,20 }, { 11,8, 20,8, 11,12, 20,12 }, { 16,12, 20,12, 16,16, 20,16 },
};
static const int8_t w_line[] = { 0,0, 4,0, 4,13, 10,7, 16,13, 16,0, 20,0, 20,20, 16,20, 10,14, 4,20, 0,20 };
static const int8_t w_fill[][8] = {
	{ 0,0, 4,0, 0,20, 4,20 }, { 16,0, 20,0, 16,20, 20,20 },
	{ 4,13, 10,7, 4,20, 10,14 }, { 10,7, 16,13, 10,14, 16,20 },
};
#define GLYPH(l, h, nh, f) { l, sizeof(l) / 2, h, nh, f, sizeof(f) / 8 }
static const Glyph logo[5] = {
	GLYPH(p_line, p_hole, 4, p_fill), GLYPH(e_line, 0, 0, e_fill),
	GLYPH(n_line, 0, 0, n_fill),      GLYPH(g_line, 0, 0, g_fill),
	GLYPH(w_line, 0, 0, w_fill),
};

#define LOGO_X    18
#define LOGO_Y    44
#define LOGO_STEP 48      /* letter to letter */
#define LOGO_SIZE 40

/* Yellow at the left, red in the middle, blue at the right, and a glint that
 * sweeps across every few seconds. */
static uint32_t logo_rgb(int x)
{
	int t = clampi((x - LOGO_X) * 512 / (SCREEN_W - 2 * LOGO_X), 0, 512);
	int r, g, b;
	if (t < 256) {
		r = 255; g = 230 - (t * 200 >> 8); b = 20 + (t * 20 >> 8);
	} else {
		t -= 256;
		r = 255 - (t * 195 >> 8); g = 30 + (t * 50 >> 8); b = 40 + (t * 215 >> 8);
	}
	int d = iabs(x - (int) (drift * 4 % 1200));
	if (d < 32) {
		int k = (32 - d) * 5;
		r = imin(255, r + k); g = imin(255, g + k); b = imin(255, b + k);
	}
	return RGB(r, g, b);
}

/* Gouraud line (GPU command 0x50 + 2). */
static void neon_line(int x0, int y0, int x1, int y1, int k)
{
	uint32_t *p = (uint32_t *) gfx_prim(Z_SHIP, 20);
	if (!p)
		return;
	p[1] = 0x52000000 | rgb_scale(logo_rgb(x0), k);
	p[2] = ((uint32_t) y0 << 16) | x0;
	p[3] = rgb_scale(logo_rgb(x1), k);
	p[4] = ((uint32_t) y1 << 16) | x1;
	gfx_lines++;
}

static void neon_loop(int x, int y, const int8_t *v, int n)
{
	for (int i = 0; i < n; i++) {
		int j = i + 1 < n ? i + 1 : 0;
		int x0 = x + v[i * 2] * LOGO_SIZE / 20, y0 = y + v[i * 2 + 1] * LOGO_SIZE / 20;
		int x1 = x + v[j * 2] * LOGO_SIZE / 20, y1 = y + v[j * 2 + 1] * LOGO_SIZE / 20;
		neon_line(x0, y0, x1, y1, 256);
		neon_line(x0 + 1, y0 + 1, x1 + 1, y1 + 1, 110);   /* a softer second line */
	}
}

static void logo_draw(void)
{
	/* The O: shield ring and ship, facing up. */
	static const int8_t ship[8][2] = {
		{ 0, 13 }, { 13, 2 }, { 7, -10 }, { 9, 0 }, { 0, 6 }, { -9, 0 }, { -7, -10 }, { -13, 2 },
	};
	int cx = LOGO_X + LOGO_SIZE / 2, cy = LOGO_Y + LOGO_SIZE / 2;
	for (int ring = 0; ring < 2; ring++) {
		int r = LOGO_SIZE / 2 + 2 - ring * 2, px = 0, py = 0;
		for (int i = 0; i <= 32; i++) {
			int x = cx + ((icos(i * 128 & 4095) * r + 2048) >> 12);
			int y = cy + ((isin(i * 128 & 4095) * r + 2048) >> 12);
			if (i)
				neon_line(px, py, x, y, ring ? 110 : 256);
			px = x; py = y;
		}
	}
	for (int i = 0; i < 8; i++) {
		int j = (i + 1) & 7;
		gfx_line(Z_SHIP, cx + ship[i][0], cy + ship[i][1], cx + ship[j][0], cy + ship[j][1],
		         RGB(255, 255, 255));
	}

	for (int l = 0; l < 5; l++) {
		const Glyph *g = &logo[l];
		int x = LOGO_X + LOGO_STEP * (l + 1), y = LOGO_Y;
		neon_loop(x, y, g->line, g->nline);
		neon_loop(x, y, g->hole, g->nhole);
		for (int i = 0; i < g->nfill; i++) {
			uint32_t *p = (uint32_t *) gfx_prim(Z_SHIP, 36);
			if (!p)
				return;
			for (int k = 0; k < 4; k++) {
				int vx = x + g->fill[i][k * 2] * LOGO_SIZE / 20;
				int vy = y + g->fill[i][k * 2 + 1] * LOGO_SIZE / 20;
				p[1 + k * 2] = rgb_scale(logo_rgb(vx), 40 + (vy - y));
				p[2 + k * 2] = ((uint32_t) vy << 16) | vx;
			}
			p[1] |= 0x3a000000;   /* gouraud quad, semi-transparent */
		}
	}
}

/* ------------------------------------------------------------------------ */

static const char *card_message(void)
{
	switch (scores_card) {
	case CARD_OK:          return "SAVED TO MEMORY CARD";
	case CARD_NONE:        return "NO MEMORY CARD IN SLOT 1: NOT SAVED";
	case CARD_UNFORMATTED: return "MEMORY CARD NOT FORMATTED: NOT SAVED";
	case CARD_FULL:        return "MEMORY CARD FULL: NOT SAVED";
	default:               return "MEMORY CARD ERROR: NOT SAVED";
	}
}

static void press_start(int y)
{
	if (blink & 32)
		gfx_text_centre(y, "PRESS START", WHITE);
}

static void draw_table(void)
{
	char line[40];
	gfx_letters(Z_SHIP, SCREEN_W / 2, 20, 14, "HIGH SCORES", RGB(255, 200, 60));
	for (int i = 0; i < NUM_SCORES; i++) {
		const Score *s = &scores[i];
		if (s->score)
			snprintf(line, sizeof(line), "%2d.  %-3s  %10d", i + 1, s->name, (int) s->score);
		else
			snprintf(line, sizeof(line), "%2d.  ---           0", i + 1);
		uint32_t rgb = i == result ? ((blink & 16) ? RGB(128, 110, 30) : WHITE)
		             : s->score ? RGB(80, 128, 120) : DIM;
		gfx_text_rgb(SCREEN_W / 2 - 4 * 20, 50 + i * 13, line, rgb);
	}
	gfx_shade(Z_SHIP, 0, 0, SCREEN_W, SCREEN_H);
	gfx_shade(Z_SHIP, 48, 10, 224, 180);
}

void title_start(void)
{
	demo = 0;
	sound_mute = 0;
	sound_stop_loops();
	enemies_clear();
	particles_clear();
	player_new_game();
	player.state = ST_INACTIVE;
	game_mode = GAME_TITLE;
	page = PAGE_TITLE;
	timer = 0;
	result = -1;
	music_play(TRACK_MENU);
}

static void show_scores(int place)
{
	game_mode = GAME_TITLE;
	page = PAGE_SCORES;
	timer = 0;
	result = place;
}

void title_step(const Input *in)
{
	background_step();
	timer++;
	blink++;
	if (save_wait)
		return;
	if (in->pressed & PAD_START) {
		sound_play(SFX_MENU);
		new_game(0);
		return;
	}
	if (page == PAGE_TITLE) {
		if (timer >= TITLE_TIME) {
			/* A card put in since we last looked: pick up its scores. */
			if (scores_card != CARD_OK)
				scores_load();
			show_scores(-1);
		}
		return;
	}
	/* The table. After a save that failed, offer another go. */
	if (result >= 0 && (in->pressed & PAD_TRIANGLE) && scores_unsaved()) {
		timer = 0;
		save_wait = 3;
	}
	if (timer >= (result >= 0 ? RESULT_TIME : SCORES_TIME)) {
		result = -1;
		demo_timer = 0;
		new_game(1);
	}
}

void title_draw(void)
{
	if (demo) {
		gfx_text_centre(SCREEN_H - 44, "DEMO", DIM);
		press_start(SCREEN_H - 30);
		return;
	}
	if (page == PAGE_TITLE) {
		char line[32];
		logo_draw();
		gfx_text_centre(94, "FOR PLAYSTATION", DIM);
		press_start(136);
		snprintf(line, sizeof(line), "HIGH SCORE %d", (int) scores[0].score);
		if (scores[0].score)
			gfx_text_centre(158, line, RGB(80, 128, 120));
		gfx_text_centre(192, "LEFT STICK: MOVE   RIGHT STICK: FIRE", DIM);
		gfx_text_centre(204, "R1: BOMB   START: PAUSE", DIM);
		gfx_shade(Z_SHIP, 0, 0, SCREEN_W, SCREEN_H);
		gfx_shade(Z_SHIP, 0, 186, SCREEN_W, 32);
		return;
	}
	draw_table();
	if (save_wait) {
		gfx_text_centre(200, "SAVING: DON'T REMOVE THE MEMORY CARD", WHITE);
	} else if (result >= 0) {
		gfx_text_centre(198, card_message(), scores_card == CARD_OK ? RGB(60, 128, 70) : RGB(128, 60, 50));
		if (scores_unsaved())
			gfx_text_centre(210, "TRIANGLE: TRY AGAIN", WHITE);
		press_start(224);
	} else {
		press_start(204);
	}
}

/* The demo: main.c calls this each step while it runs. */
int demo_step(const Input *in)
{
	blink++;
	if (in->pressed & PAD_START) {
		sound_mute = 0;
		sound_play(SFX_MENU);
		new_game(0);
		return 0;
	}
	if (++demo_timer >= DEMO_TIME) {
		title_start();
		return 0;
	}
	return 1;
}

/* ------------------------------------------------------------------------ */
/* Entering initials, with the PC game's character set and order.            */

static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ1234567890 ";
#define NUM_LETTERS ((int) sizeof(letters) - 1)

static int initial[3];   /* kept, so next time starts from your last ones */
static int entry_pos, entry_score, entry_timer, entry_dir, entry_repeat;

void entry_start(int score)
{
	game_mode = GAME_ENTRY;
	entry_score = score;
	entry_pos = entry_timer = entry_dir = entry_repeat = 0;
	enemies_clear();
	particles_clear();
}

static void entry_done(void)
{
	char name[4] = { 0 };
	for (int i = 0; i < 3; i++)
		name[i] = letters[initial[i]];
	sound_play(SFX_EXTRA_LIFE);
	show_scores(scores_add(name, entry_score));
	save_wait = 3;
}

void entry_step(const Input *in)
{
	background_step();
	blink++;
	if (++entry_timer < 30)
		return;                /* let go of the fire button first */

	/* Stick or D-pad: 1 up, 2 down, 3 left, 4 right, with auto-repeat. */
	int dir = 0;
	if (imax(iabs(in->mx), iabs(in->my)) > F(.5))
		dir = iabs(in->my) >= iabs(in->mx) ? (in->my < 0 ? 1 : 2) : (in->mx < 0 ? 3 : 4);
	int act = 0;
	if (dir != entry_dir) {
		entry_dir = dir;
		entry_repeat = 20;
		act = dir;
	} else if (dir && --entry_repeat <= 0) {
		entry_repeat = 6;
		act = dir;
	}
	if (act == 1 || act == 2)
		initial[entry_pos] = (initial[entry_pos] + (act == 1 ? 1 : NUM_LETTERS - 1)) % NUM_LETTERS;
	else if (act)
		entry_pos = (entry_pos + (act == 4 ? 1 : 2)) % 3;

	if (in->pressed & PAD_START) {
		entry_done();
		return;
	}
	if (in->pressed & PAD_CROSS) {
		if (entry_pos == 2) {
			entry_done();
			return;
		}
		entry_pos++;
		act = 1;
	} else if ((in->pressed & PAD_CIRCLE) && entry_pos > 0) {
		entry_pos--;
		act = 1;
	}
	if (act)
		sound_play(SFX_MENU);
}

void entry_draw(void)
{
	char text[16];
	gfx_letters(Z_SHIP, SCREEN_W / 2, 28, 18, "HIGH SCORE", RGB(255, 200, 60));
	snprintf(text, sizeof(text), "%d", entry_score);
	gfx_letters(Z_SHIP, SCREEN_W / 2, 64, 14, text, RGB(200, 220, 255));
	gfx_text_centre(98, "ENTER YOUR INITIALS", WHITE);

	for (int i = 0; i < 3; i++) {
		int x = SCREEN_W / 2 + (i - 1) * 52, on = i == entry_pos;
		char c[2] = { letters[initial[i]], 0 };
		uint32_t rgb = on ? RGB(255, 255, 255) : RGB(90, 110, 140);
		gfx_letters(Z_SHIP, x, 120, 32, c, rgb);
		gfx_letters(Z_SHIP, x + 1, 120, 32, c, rgb_scale(rgb, 128));
		if (on && !(blink & 16))
			continue;
		gfx_line(Z_SHIP, x - 18, 160, x + 18, 160, rgb);
		gfx_line(Z_SHIP, x - 18, 161, x + 18, 161, rgb);
	}
	gfx_text_centre(184, "UP/DOWN: LETTER   LEFT/RIGHT: MOVE", DIM);
	gfx_text_centre(198, "X: NEXT   START: DONE", DIM);
	gfx_shade(Z_SHIP, 24, 14, 272, 204);
}

/* The card write holds everything up for a second or so, so it waits until
 * the message is on the screen. Called after each gfx_flip(). */
void entry_save(void)
{
	if (save_wait && --save_wait == 0) {
		int score = result >= 0 ? scores[result].score : -1;
		char name[4];
		if (result >= 0)
			memcpy(name, scores[result].name, 4);
		scores_save();
		/* Scores merged in from the card can move ours down the table. */
		if (result >= 0) {
			int i = 0;
			while (i < NUM_SCORES && (scores[i].score != score || memcmp(scores[i].name, name, 4)))
				i++;
			result = i < NUM_SCORES ? i : NUM_SCORES;
		}
	}
}
