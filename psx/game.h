/*
 * OpenGW for PlayStation: shared declarations.
 * Licence: GPL-3.0, same as OpenGW.
 */
#pragma once

#include <stdint.h>
#include <psxgpu.h>
#include <psxgte.h>
#include <psxpad.h>

/* ------------------------------------------------------------------------ */
/* Fixed point: 20.12 everywhere unless noted. World units are OpenGW's.    */

#define FX      12
#ifndef ONE
#define ONE     (1 << FX)   /* psxgte.h also defines this as 4096 */
#endif
#define F(v)    ((int)((v) * ONE))  /* constants only */
#define TWO_PI  25736               /* 2*pi in 20.12 */
#define HALF_PI 6434

static inline int iabs(int v) { return v < 0 ? -v : v; }
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline int fmul(int a, int b) { return (a * b) >> FX; }  /* |a*b| < 2^31 */

uint32_t rnd(void);                         /* 16 random bits */
static inline int rnd_fixed(int range)      /* 0 <= result < range */
{
	if (range <= 0)
		return 0;
	uint32_t r = (rnd() << 16) | rnd();
	return (int)(r % (uint32_t) range);
}
static inline int rnd_signed(int range) { return rnd_fixed(range * 2) - range; }

int  fsin(int a);                           /* a in radians, 20.12 */
int  fcos(int a);
int  wrap_angle(int a);                     /* into [0, 2pi) */
int  vec_unit(int dx, int dy, int *ux, int *uy);  /* returns length */
int  fatan2(int y, int x);                  /* radians in [0, 2pi) */
int  diff_angle(int a1, int a2);            /* a1 - a2 in (-pi, pi] */
/* Length estimate, max + 3/8 min: within 7%, no square root. */
static inline int approx_len(int x, int y)
{
	x = x < 0 ? -x : x;
	y = y < 0 ? -y : y;
	return x > y ? x + ((y * 3) >> 3) : y + ((x * 3) >> 3);
}
int  vec_len_small(int x, int y);           /* exact for |v| < ~5 units */
void clamp2d(int *x, int *y, int max);      /* for small vectors (speeds) */
static inline void rotate2d(int *x, int *y, int c, int s)
{
	int nx = (*x * c - *y * s) >> FX;
	int ny = (*x * s + *y * c) >> FX;
	*x = nx;
	*y = ny;
}

/* ------------------------------------------------------------------------ */
/* Arena                                                                    */

#define ARENA_W   132
#define ARENA_H   88
#define ARENA_WF  (ARENA_W * ONE)
#define ARENA_HF  (ARENA_H * ONE)

/* Keep a circle of radius r inside the arena; returns which walls it hit
 * (bit 0 = x, bit 1 = y). Mirrors grid::hitTest. */
int arena_clamp(int *x, int *y, int r);

/* ------------------------------------------------------------------------ */
/* Graphics (gfx.c)                                                          */

#define SCREEN_W    320
#define SCREEN_H    240
#define OT_LEN      8
#define Z_HUD       0
#define Z_SHIP      1
#define Z_BULLETS   2
#define Z_ENEMIES   3
#define Z_PARTICLES 4
#define Z_BORDER    5
#define Z_GRID      (OT_LEN - 1)

#define RGB(r, g, b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16))
uint32_t rgb_scale(uint32_t c, int k);      /* k: 0..256 */

/* 4 pixels per world unit: the arena is 528x352 px and the camera scrolls. */
#define PX_SHIFT   (FX - 2)
#define ARENA_WPX  (ARENA_W << 2)
#define ARENA_HPX  (ARENA_H << 2)
extern int cam_x, cam_y;
static inline int to_sx(int x) { return (x >> PX_SHIFT) - cam_x; }
static inline int to_sy(int y) { return (y >> PX_SHIFT) - cam_y; }

/* Views. Top-down 3D: the grid is a floor GRID_DEPTH_3D below the play
 * plane, seen through the GTE, and the play plane projects exactly as in 2D.
 * Tilted 3D: the camera leans back 40 degrees, everything goes through the
 * GTE and the grid is the floor the shapes stand on. */
enum { VIEW_FLAT, VIEW_TOP, VIEW_TILT };
extern int view_3d;         /* VIEW_*: non-zero for either 3D view */
extern int view_tilt;       /* view_3d == VIEW_TILT */
#define GRID_DEPTH_3D 160   /* grid at 320 / 480 = 0.67 scale top-down */
static inline int grid_depth(void) { return view_tilt ? 0 : GRID_DEPTH_3D; }
void     view_set_3d(int mode);
void     view_begin(void);                        /* once a frame, after cam_x/y */
extern int view_cx8, view_cy8;                    /* look point, 1/8 world pixels */

/* RTPS on (x, y, z), straight from and to CPU registers. (The SDK's
 * gte_ldv0 reads an SVECTOR through memory the compiler doesn't know the
 * asm reads, so it may never store it.) All three are in eighths of a world
 * pixel, so that shapes keep their form when they're small: whole pixels,
 * magnified, made circles lumpy. z is depth below the play plane. Returns
 * packed screen xy. */
static inline uint32_t view_project_8ths(int x8, int y8, int z8)
{
	uint32_t vxy = ((uint32_t) (y8 - view_cy8) << 16) | ((x8 - view_cx8) & 0xffff);
	uint32_t r;
	__asm__ volatile(
		"mtc2  %1, $0\n\t"
		"mtc2  %2, $1\n\t"
		"nop\n\t"
		"nop\n\t"
		"cop2  0x0180001\n\t"   /* RTPS, sf = 1 */
		"mfc2  %0, $14\n\t"      /* SXY2: waits for the GTE */
		"nop\n\t"
		: "=r" (r) : "r" (vxy), "r" (z8));
	return r;
}
static inline uint32_t view_project_pxz(int px, int py, int z)   /* whole world pixels */
{
	return view_project_8ths(px << 3, py << 3, z << 3);
}
void     view_extent(int z, int *left, int *right, int *top, int *bottom);   /* world px seen */
void     view_draw_border(uint32_t rgb);

/* World 20.12 on the play plane -> screen. */
static inline void project(int x, int y, int *sx, int *sy)
{
	if (view_tilt) {
		uint32_t r = view_project_8ths(x >> (PX_SHIFT - 3), y >> (PX_SHIFT - 3), 0);
		*sx = (int16_t) r;
		*sy = (int16_t) (r >> 16);
	} else {
		*sx = to_sx(x);
		*sy = to_sy(y);
	}
}

/* A short world vector (20.12) on the play plane -> screen pixels. Tilted,
 * at the look point's scale: 1.3 across, 1.3 cos 40 = 1.0 up and down. Good
 * enough for sparks and missiles, and saves projecting their other end. */
static inline int span_x(int v) { return (view_tilt ? v + (v >> 2) + (v >> 4) : v) >> PX_SHIFT; }
static inline int span_y(int v) { return v >> PX_SHIFT; }

/* World 20.12 at a height above the play plane (z < 0 is up) -> packed. */
static inline uint32_t project_z(int x, int y, int z)
{
	if (view_3d)
		return view_project_8ths(x >> (PX_SHIFT - 3), y >> (PX_SHIFT - 3), z << 3);
	return ((uint32_t) to_sy(y) << 16) | (to_sx(x) & 0xffff);
}

void  gfx_init(void);
void  gfx_flip(void);          /* shows the frame game_ticks refreshes after the last */
extern int update_lines;       /* scanlines those steps took */
extern int game_ticks;         /* game steps per drawn frame: 1, up to 3 while overloaded */
void *gfx_prim(int z, int size);
void  gfx_line(int z, int x0, int y0, int x1, int y1, uint32_t rgb);
void  gfx_line_world(int z, int x0, int y0, int x1, int y1, uint32_t rgb);
void  gfx_text(int x, int y, const char *text);
void  gfx_text_rgb(int x, int y, const char *text, uint32_t rgb);   /* 128 = full */
void  gfx_text_centre(int y, const char *text, uint32_t rgb);
void  gfx_letters(int z, int cx, int y, int size, const char *text, uint32_t rgb);
void  gfx_shade(int z, int x, int y, int w, int h);   /* halve what's behind */
void  gfx_circle(int z, int x, int y, int r, uint32_t rgb, int segments);
void  gfx_strips(int z, const uint32_t *xy, const uint8_t *strips, uint32_t rgb);
void  gfx_sphere(int z, int x, int y, int r, int height, uint32_t rgb, int segments, int solid);
void  gfx_solid(int z, int n, const int *wx, const int *wy, const uint8_t *strips,
                const uint8_t (*edges)[2], int nedges, int cx, int cy, int height,
                uint32_t rgb);

extern int gfx_lines;          /* line segments queued this frame */
extern int gfx_prims_dropped;  /* primitives that didn't fit, ever */
extern int t_cpu, t_gpu;       /* scanlines used last frame */
extern int frames_dropped;
#define LINES_PER_FRAME 263

/* ------------------------------------------------------------------------ */
/* Grid (grid.c)                                                             */

extern int grid_passes;
extern int grid_glow;
extern int input_digital;
extern int shed_load;
void grid_init(void);
void grid_push(int x, int y, int r, int s);           /* disc push */
void grid_ring(int x, int y, int r, int w, int s);    /* ring push */
void grid_update(void);        /* once a game step */
void grid_project(void);       /* once a drawn frame, before grid_draw */
void grid_draw(void);

/* ------------------------------------------------------------------------ */
/* Particles (particles.c)                                                   */

extern int particles_alive;
void particles_clear(void);
/* (dx, dy): unit direction; (0, 0) = all directions. spread: sideways
 * jitter (ONE = up to 45 degrees). */
void emit(int x, int y, int dx, int dy, int spread, int speed_min, int speed_rnd,
          int count, int life, uint32_t rgb);
void particles_update(void);
void particles_draw(void);

/* ------------------------------------------------------------------------ */
/* Input                                                                     */

typedef struct {
	int mx, my;         /* move, length <= 1 */
	int fx, fy;         /* fire direction, length <= 1 */
	int move_full;      /* stick pushed past 60% (or digital) */
	uint16_t pressed;   /* went down this frame */
	uint16_t held;
} Input;

void input_init(void);
void input_read(Input *in);

/* Port 1, shared by the pad and the memory card. */
void port_select(void);
void port_deselect(void);
int  port_byte(uint8_t tx, uint8_t *rx, int wait);

/* ------------------------------------------------------------------------ */
/* Player (player.c)                                                         */

enum { ST_INACTIVE, ST_SPAWNING, ST_RUNNING, ST_DESTROYED, ST_INDICATING };

typedef struct {
	int state, timer;
	int x, y;
	int hx, hy;             /* heading, unit vector */
	int vx, vy;             /* this frame's movement, for bullet inheritance */
	int dx, dy;             /* drift: black holes pull the ship */
	int shield;             /* frames of shield left */
	int fire_timer, bomb_timer;
	int weapon;             /* 0-2: firing pattern (player.cpp firePattern1-3) */
	int weapon_counter;     /* points towards the next weapon change */
	int fire_alt;           /* pattern 2 alternates pairs and singles */
	int lives, bombs;
	int score, multiplier, kills;
	int life_counter, bomb_counter;
	int respawn_timer;
	int invincible;         /* debug */
} Player;

extern Player player;

#define MAX_BULLETS 128          /* pattern 3 keeps ~100 in the air */
typedef struct {
	int x, y, vx, vy;
	int dx, dy;             /* drift: repulsor shields push bullets aside */
	int alive;
	int type;               /* the weapon that fired it */
} Bullet;
extern Bullet bullets[MAX_BULLETS];
extern int bullets_alive;

void player_new_game(void);
void player_update(const Input *in);
void player_draw(void);
void player_kill(void);
void player_add_kill(int points, int x, int y, uint32_t rgb);   /* shows the points there */
void player_debug_next_weapon(void);
int  player_shielded(void);
int  bomb_active(void);

/* ------------------------------------------------------------------------ */
/* Enemies (enemies.c)                                                       */

enum {
	EN_WANDERER, EN_GRUNT, EN_SPINNER, EN_TINYSPINNER, EN_WEAVER, EN_MAYFLY,
	EN_SNAKE, EN_BLACKHOLE, EN_REPULSOR, EN_PROTON,
	EN_NUM_TYPES
};

enum { KILL_MISSILE, KILL_OTHER, KILL_BOMB };

void enemies_clear(void);
void enemies_update(void);
void enemies_draw(void);
int  enemies_count(int type);       /* not inactive */
int  enemies_active_total(void);
int  enemies_live_total(void);       /* spawning or running */
int  enemy_spawn(int type, int x, int y, int wave);   /* returns index or -1 */
int  enemy_radius(int type);
int  enemies_wave_alive(int wave);
void enemies_bullets_collide(void);
void enemies_player_collide(void);
void enemies_bomb(int x, int y, int r_inner, int r_outer);
void enemies_destroy_all(int except);
void enemies_steer_bullet(Bullet *b);   /* black holes bend, repulsors deflect */
void enemies_debug_spawn_specials(void);
void enemies_autopilot(Input *in);      /* the attract mode's player */

/* Active black holes, for particles (refreshed by enemies_update). */
#define MAX_HOLES 8
typedef struct {
	int x, y;
	int r;      /* hit radius */
	int pull;   /* grid/particle attractor strength, 20.12 */
} Hole;
extern Hole holes[MAX_HOLES];
extern int  num_holes;

/* ------------------------------------------------------------------------ */
/* Spawner (spawner.c)                                                       */

void spawner_init(void);
void spawner_update(void);
int  spawner_index(void);
void spawner_debug_advance(int steps);

/* ------------------------------------------------------------------------ */
/* Game (main.c)                                                             */

enum { GAME_PLAYING, GAME_PAUSED, GAME_OVER, GAME_TITLE, GAME_ENTRY };
extern int game_mode;
extern int demo;            /* GAME_PLAYING, but the game plays itself */
extern uint32_t frame_count;
void game_over(void);

/* sound.c: effects on the SPU. IDs (SFX_*) come from sfx_table.h. */
#include "sfx_table.h"
enum { LOOP_FIRE, LOOP_THRUST, LOOP_NOISE, LOOP_MAYFLIES, LOOP_HUM, LOOP_REPULSOR, LOOP_COUNT };
void sound_init(void);
void sound_update(void);
void sound_play(int id);
void sound_play_at(int id, int x);        /* panned by x relative to the ship */
void sound_loop(int slot, int id, int pitch);   /* id < 0: off; pitch 4.12 */
void sound_stop_loops(void);
extern int sound_mute;                    /* nothing new starts (the demo) */

/* music.c: CD audio tracks. */
enum { TRACK_GAME = 2, TRACK_MENU = 3 };
void music_init(void);
void music_play(int track);   /* loops it; 0 stops */
void music_duck(int on);
void music_update(void);

/* memcard.c: one file on the memory card in slot 1. */
enum { CARD_OK, CARD_NONE, CARD_UNFORMATTED, CARD_FULL, CARD_ERROR, CARD_NO_FILE };
#define CARD_FRAME 128
int card_load(void *data);          /* CARD_FRAME bytes */
int card_save(const void *data);    /* creates the file if need be */

/* scores.c: the high score table. */
#define NUM_SCORES 10
typedef struct { int32_t score; char name[4]; } Score;
extern Score scores[NUM_SCORES];
extern int   scores_card;           /* CARD_*: how the last load or save went */
void scores_load(void);
void scores_save(void);
int  scores_qualifies(int score);
int  scores_add(const char *name, int score);   /* returns the place, 0 = top */
int  scores_unsaved(void);          /* some entries aren't on the card */

/* title.c: title screen, high score table, demo and entering initials. */
void title_start(void);
void title_step(const Input *in);   /* a game step in GAME_TITLE */
void title_draw(void);
void entry_start(int score);
void entry_step(const Input *in);   /* ... in GAME_ENTRY */
void entry_draw(void);
void entry_save(void);              /* after gfx_flip: writes when it's time */
int  demo_step(const Input *in);    /* 0 once the demo has ended */
void new_game(int as_demo);         /* main.c */
