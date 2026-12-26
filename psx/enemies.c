/*
 * Enemies: grunt, wanderer, weaver, spinner, tiny spinner, mayfly, snake,
 * black hole, repulsor and proton (entity*.cpp), black hole gravity
 * (blackholes.cpp), the enemy pool and collisions (enemies.cpp,
 * players.cpp, bomb.cpp) and the line fragments enemies break into
 * (entityline.cpp).
 *
 * Differences from the PC version:
 *  - Fixed pool sizes per type (252 enemies in all, PC: 1362).
 *  - Collisions use an 8-unit bucket grid instead of testing every pair.
 *    Black holes (whose radius grows) and snake tails are tested apart.
 *  - Explosions emit 15 particles instead of 60, with shorter lifetimes.
 *  - A snake's tail follows a history of where its head has been, which is
 *    what the PC's chain of per-segment queues works out to.
 *  - Protons are octagons, not 16-sided circles.
 *  - A repulsor's shield lines don't break into fragments when it dies.
 *
 * Licence: GPL-3.0, same as OpenGW.
 */
#include "game.h"

/* ------------------------------------------------------------------------ */
/* Models (vertex lists and edges copied from the PC constructors)          */

typedef struct {
	int nverts, nedges;
	const int16_t (*v)[2];
	const uint8_t (*e)[2];
	const uint8_t *strips;   /* the edges as polylines: count, indices, ..., 0 */
} Model;

#define V(x, y) { F(x), F(y) }

static const int16_t grunt_v[][2]    = { V(0, 1), V(1, 0), V(0, -1), V(-1, 0) };
static const uint8_t grunt_e[][2]    = { {0, 1}, {1, 2}, {2, 3}, {3, 0} };

static const int16_t wanderer_v[][2] = { V(0, 0), V(0, 1), V(1, 1), V(1, 0), V(1, -1),
                                         V(0, -1), V(-1, -1), V(-1, 0), V(-1, 1) };
static const uint8_t wanderer_e[][2] = { {0, 1}, {1, 2}, {2, 0}, {0, 3}, {3, 4}, {4, 0},
                                         {0, 5}, {5, 6}, {6, 0}, {0, 7}, {7, 8}, {8, 0} };

static const int16_t weaver_v[][2]   = { V(0, 1), V(1, 0), V(0, -1), V(-1, 0),
                                         V(-1, 1), V(1, 1), V(1, -1), V(-1, -1) };
static const uint8_t weaver_e[][2]   = { {0, 1}, {1, 2}, {2, 3}, {3, 0},
                                         {4, 5}, {5, 6}, {6, 7}, {7, 4} };

static const int16_t spinner_v[][2]  = { V(0, 0), V(-1, 1), V(1, 1), V(1, -1), V(-1, -1) };
static const uint8_t spinner_e[][2]  = { {1, 0}, {0, 3}, {4, 0}, {0, 2},
                                         {2, 3}, {3, 4}, {4, 1}, {1, 2} };

static const int16_t mayfly_v[][2]   = { V(-.25, 1.25), V(.25, 1.25), V(1.2, -.5),
                                         V(1, -.9), V(-1, -.9), V(-1.2, -.5) };
static const uint8_t mayfly_e[][2]   = { {0, 3}, {1, 4}, {2, 5} };

/* Snake head (the PC lists edge 0-1 twice; once is enough here). */
static const int16_t snake_v[][2]    = { V(0, 1.53), V(.4, 1.404), V(.71, 1.0575), V(.9, .558),
                                         V(.9, .135), V(.68, -.288), V(.46, -.513), V(0, 0),
                                         V(-.46, -.513), V(-.68, -.288), V(-.9, .135),
                                         V(-.9, .558), V(-.71, 1.0575), V(-.4, 1.404) };
static const uint8_t snake_e[][2]    = { {0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 6}, {6, 7},
                                         {7, 8}, {8, 9}, {9, 10}, {10, 11}, {11, 12}, {12, 13},
                                         {13, 0} };
static const int16_t segment_v[][2]  = { V(0, .9), V(.6, -.6), V(-.6, -.6) };
static const uint8_t segment_e[][2]  = { {0, 1}, {1, 2}, {2, 0} };

/* Repulsor, with the PC's .12 scale baked in (its raw coordinates don't fit
 * in 16 bits as 20.12). */
static const int16_t repulsor_v[][2] = { V(.96, -.12), V(.96, .96), V(1.38, 1.44), V(1.8, .96),
                                         V(1.8, -.6), V(.6, -1.68), V(-.6, -1.68), V(-1.8, -.6),
                                         V(-1.8, .96), V(-1.38, 1.44), V(-.96, .96),
                                         V(-.96, -.12) };
static const uint8_t repulsor_e[][2] = { {0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 6}, {6, 7},
                                         {7, 8}, {8, 9}, {9, 10}, {10, 11}, {11, 0}, {0, 6},
                                         {11, 5}, {8, 10}, {1, 3} };

/* Proton: an octagon of radius 1.2. */
static const int16_t proton_v[][2]   = { V(1.2, 0), V(.849, .849), V(0, 1.2), V(-.849, .849),
                                         V(-1.2, 0), V(-.849, -.849), V(0, -1.2), V(.849, -.849) };
static const uint8_t proton_e[][2]   = { {0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 6}, {6, 7},
                                         {7, 0} };

/* Polylines covering each model's edges once, so a model goes to the GPU as
 * one or two packets instead of one per edge. */
static const uint8_t grunt_s[]    = { 5, 0, 1, 2, 3, 0, 0 };
static const uint8_t wanderer_s[] = { 13, 0, 1, 2, 0, 3, 4, 0, 5, 6, 0, 7, 8, 0, 0 };
static const uint8_t weaver_s[]   = { 5, 0, 1, 2, 3, 0, 5, 4, 5, 6, 7, 4, 0 };
static const uint8_t spinner_s[]  = { 8, 1, 0, 3, 2, 0, 4, 1, 2, 2, 3, 4, 0 };
static const uint8_t mayfly_s[]   = { 2, 0, 3, 2, 1, 4, 2, 2, 5, 0 };
static const uint8_t snake_s[]    = { 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0, 0 };
static const uint8_t segment_s[]  = { 4, 0, 1, 2, 0, 0 };
static const uint8_t repulsor_s[] = { 13, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0,
                                      2, 0, 6, 2, 11, 5, 2, 8, 10, 2, 1, 3, 0 };
static const uint8_t proton_s[]   = { 9, 0, 1, 2, 3, 4, 5, 6, 7, 0, 0 };

#define MODEL(n) { sizeof(n##_v) / sizeof(n##_v[0]), sizeof(n##_e) / sizeof(n##_e[0]), n##_v, n##_e, n##_s }
static const Model m_grunt = MODEL(grunt), m_wanderer = MODEL(wanderer),
                   m_weaver = MODEL(weaver), m_spinner = MODEL(spinner),
                   m_mayfly = MODEL(mayfly), m_snake = MODEL(snake),
                   m_segment = MODEL(segment), m_repulsor = MODEL(repulsor),
                   m_proton = MODEL(proton);

/* ------------------------------------------------------------------------ */
/* Types                                                                    */

typedef struct {
	const Model *model;
	int      scale, radius, score;
	uint32_t rgb;
	int      pool_start, pool_count;
	int      spawn_time;
	int      blink_div;    /* indicate-state blink rate */
	int      destroy_time; /* frames of debris after a hit */
} TypeInfo;

/* Pool sizes: PC is wanderer 100, grunt 200, spinner 100, tiny 100,
 * weaver 200, mayfly 400, snake 50, black hole 8, repulsor 4, proton 200. */
#define POOL_WANDERER  16
#define POOL_GRUNT     48
#define POOL_SPINNER   16
#define POOL_TINY      32
#define POOL_WEAVER    32
#define POOL_MAYFLY    48
#define POOL_SNAKE     8
#define POOL_BLACKHOLE 8
#define POOL_REPULSOR  4
#define POOL_PROTON    40

#define START_WANDERER  0
#define START_GRUNT     (START_WANDERER + POOL_WANDERER)
#define START_SPINNER   (START_GRUNT + POOL_GRUNT)
#define START_TINY      (START_SPINNER + POOL_SPINNER)
#define START_WEAVER    (START_TINY + POOL_TINY)
#define START_MAYFLY    (START_WEAVER + POOL_WEAVER)
#define START_SNAKE     (START_MAYFLY + POOL_MAYFLY)
#define START_BLACKHOLE (START_SNAKE + POOL_SNAKE)
#define START_REPULSOR  (START_BLACKHOLE + POOL_BLACKHOLE)
#define START_PROTON    (START_REPULSOR + POOL_REPULSOR)
#define MAX_ENEMIES     (START_PROTON + POOL_PROTON)

static const TypeInfo types[EN_NUM_TYPES] = {
	[EN_WANDERER]    = { &m_wanderer, F(1.7),  F(2.6), 25,  RGB(166, 128, 255), START_WANDERER,  POOL_WANDERER,  40, 5,  3 },
	[EN_GRUNT]       = { &m_grunt,    F(1.5),  F(3),   50,  RGB(128, 255, 255), START_GRUNT,     POOL_GRUNT,     40, 5,  3 },
	[EN_SPINNER]     = { &m_spinner,  F(1.6),  F(2.5), 100, RGB(255, 128, 255), START_SPINNER,   POOL_SPINNER,   40, 5,  3 },
	[EN_TINYSPINNER] = { &m_spinner,  F(1),    F(2.2), 50,  RGB(255, 128, 255), START_TINY,      POOL_TINY,      40, 10, 3 },
	[EN_WEAVER]      = { &m_weaver,   F(1.5),  F(2.4), 100, RGB(77, 255, 89),   START_WEAVER,    POOL_WEAVER,    40, 5,  3 },
	[EN_MAYFLY]      = { &m_mayfly,   F(0.8),  F(2.5), 50,  RGB(128, 128, 255), START_MAYFLY,    POOL_MAYFLY,    40, 10, 3 },
	[EN_SNAKE]       = { &m_snake,    F(1.25), F(3),   50,  RGB(128, 128, 255), START_SNAKE,     POOL_SNAKE,     40, 10, 3 },
	[EN_BLACKHOLE]   = { 0,           F(1.5),  F(2.5), 50,  RGB(255, 128, 128), START_BLACKHOLE, POOL_BLACKHOLE, 40, 10, 0 },
	[EN_REPULSOR]    = { &m_repulsor, F(1),    F(2.6), 100, RGB(245, 130, 89),  START_REPULSOR,  POOL_REPULSOR,  40, 5,  3 },
	[EN_PROTON]      = { &m_proton,   F(1),    F(1.2), 50,  RGB(128, 153, 255), START_PROTON,    POOL_PROTON,    0,  5,  0 },
};

int enemy_radius(int type) { return types[type].radius; }

/* ------------------------------------------------------------------------ */

typedef struct {
	uint8_t type, state, flipped, wave;
	int16_t timer;
	int x, y, vx, vy, dx, dy;   /* position, speed, drift */
	int angle, rot;
	int sx, sy;                 /* scale */
	int anim;
	int aggr;
	int hx, hy;                 /* hit/draw position (tiny spinners orbit) */
	int a0, a1, a2, a3, a4, a5, a6;   /* per type, see below */
} Enemy;

/* Per-type state:
 *   wanderer:   a0 = heading
 *   mayfly:     a0 = flip timer, a1 = flip direction, a2, a3 = target
 *   snake:      a0 = history slot, a1 = newest history entry,
 *               a2, a3 = target
 *   black hole: a0 = activated, a1 = strength, a2 = balance,
 *               a3 = balance rate, a4 = animation angle,
 *               a5 = grid pull angle, a6 = points if shot
 *   repulsor:   a0 = AI state, a1 = AI timer, a2 = shields up,
 *               a3..a5 = shield line animation (0..6) */

static Enemy enemies[MAX_ENEMIES];

/* The slots in use, so the loops needn't walk all 252. Rebuilt at the start
 * of each update; spawning adds to it. An enemy that has gone since is still
 * listed, so the loops check its state as they always did. */
static uint8_t active[MAX_ENEMIES], listed[MAX_ENEMIES];
static int     num_active;
#define FOR_ACTIVE(i) \
	for (int n_##i = 0, i; n_##i < num_active && (i = active[n_##i], 1); n_##i++)

static void active_build(void)
{
	num_active = 0;
	for (int i = 0; i < MAX_ENEMIES; i++) {
		listed[i] = enemies[i].state != ST_INACTIVE;
		if (listed[i])
			active[num_active++] = i;
	}
}

/* Snake tails. Segment i sits where the head was 4 * i frames ago (with
 * the PC's 5-entry queue per segment, each one trails the one in front by
 * 4 frames), so each snake keeps a ring of its head's recent positions. */
#define SNAKE_SEGMENTS 23
#define SNAKE_LAG      4
#define SNAKE_HIST     (SNAKE_SEGMENTS * SNAKE_LAG)
typedef struct {
	int     hx[SNAKE_HIST], hy[SNAKE_HIST];
	int16_t ha[SNAKE_HIST];
	/* This frame's segments, for hit tests and drawing. */
	int     sx[SNAKE_SEGMENTS], sy[SNAKE_SEGMENTS], sa[SNAKE_SEGMENTS];
	int     x0, y0, x1, y1;   /* bounding box of the segments */
} SnakeTail;
static SnakeTail tails[POOL_SNAKE];

/* Segment widths: (1 - i/23) * 2, capped at 1.1; height 1.4. */
static int seg_width[SNAKE_SEGMENTS];
#define SEG_HEIGHT F(1.4)
#define SEG_RADIUS F(1)
#define SEG_RGB    RGB(255, 255, 204)

Hole holes[MAX_HOLES];
int  num_holes;

/* Line fragments from explosions */
#define MAX_FRAGS 160
typedef struct {
	int x, y, hx, hy, vx, vy;
	int c, s;           /* per-frame rotation */
	int alpha;          /* 20.12, starts at 5 and decays */
	int ttl;
	uint32_t rgb;
} Frag;
static Frag frags[MAX_FRAGS];   /* live ones packed at the front */
static int  num_frags, frag_next;

/* ------------------------------------------------------------------------ */
/* Spatial buckets for collisions                                           */

#define CELL_SHIFT (FX + 3)   /* 8 units */
#define CELLS_X    ((ARENA_W >> 3) + 1)
#define CELLS_Y    ((ARENA_H >> 3) + 1)
static int16_t bucket[CELLS_Y][CELLS_X];
static int16_t bucket_next[MAX_ENEMIES];   /* next enemy in the same cell */

static inline int cell_x(int x) { return clampi(x >> CELL_SHIFT, 0, CELLS_X - 1); }
static inline int cell_y(int y) { return clampi(y >> CELL_SHIFT, 0, CELLS_Y - 1); }

/* The enemies in the cells, so separate() needn't scan every slot again. */
static uint8_t bucketed[MAX_ENEMIES];
static int     num_bucketed;

static void buckets_build(void)
{
	int16_t *b = &bucket[0][0];
	for (int i = 0; i < CELLS_X * CELLS_Y; i++)
		b[i] = -1;
	num_bucketed = 0;
	FOR_ACTIVE(i) {
		Enemy *e = &enemies[i];
		if (e->state != ST_RUNNING || e->type == EN_BLACKHOLE)
			continue;   /* black holes grow too big for the cells */
		int cx = cell_x(e->hx), cy = cell_y(e->hy);
		bucket_next[i] = bucket[cy][cx];
		bucket[cy][cx] = i;
		bucketed[num_bucketed++] = i;
	}
}

/* Squared distance in 26.6, so arena-sized values fit. */
static inline int dist2(int dx, int dy)
{
	dx >>= 6;
	dy >>= 6;
	return dx * dx + dy * dy;
}
static inline int sq6(int r) { r >>= 6; return r * r; }

/* First running enemy within r (+ its own radius) of (x, y), or -1. */
static int find_hit(int x, int y, int r)
{
	int cx = cell_x(x), cy = cell_y(y);
	for (int yy = imax(0, cy - 1); yy <= imin(CELLS_Y - 1, cy + 1); yy++)
		for (int xx = imax(0, cx - 1); xx <= imin(CELLS_X - 1, cx + 1); xx++)
			for (int i = bucket[yy][xx]; i >= 0; i = bucket_next[i]) {
				Enemy *e = &enemies[i];
				if (e->state != ST_RUNNING)
					continue;
				if (dist2(e->hx - x, e->hy - y) < sq6(r + types[e->type].radius))
					return i;
			}
	return -1;
}

/* ------------------------------------------------------------------------ */

static void tail_init(void)
{
	for (int i = 0; i < SNAKE_SEGMENTS; i++)
		seg_width[i] = imin(F(1.1), ((SNAKE_SEGMENTS - i) * F(2)) / SNAKE_SEGMENTS);
}

void enemies_clear(void)
{
	tail_init();
	for (int i = 0; i < MAX_ENEMIES; i++)
		enemies[i].state = ST_INACTIVE;
	active_build();
	num_frags = 0;
}

int enemies_count(int type)
{
	const TypeInfo *t = &types[type];
	int n = 0;
	for (int i = t->pool_start; i < t->pool_start + t->pool_count; i++)
		if (enemies[i].state != ST_INACTIVE)
			n++;
	return n;
}

int enemies_active_total(void)
{
	int n = 0;
	FOR_ACTIVE(i)
		if (enemies[i].state != ST_INACTIVE)
			n++;
	return n;
}

int enemies_live_total(void)
{
	int n = 0;
	FOR_ACTIVE(i)
		if (enemies[i].state == ST_SPAWNING || enemies[i].state == ST_RUNNING)
			n++;
	return n;
}

int enemies_wave_alive(int wave)
{
	FOR_ACTIVE(i) {
		const Enemy *e = &enemies[i];
		if (e->wave == wave && (e->state == ST_SPAWNING || e->state == ST_RUNNING))
			return 1;
	}
	return 0;
}

/* A new point 40 units away in a random direction, at least 15 units in
 * from the walls (entitySnake::updateTarget). */
static void snake_new_target(Enemy *e)
{
	int a = rnd() & 4095;
	e->a2 = clampi(e->x + 40 * icos(a), F(15), ARENA_WF - F(16));
	e->a3 = clampi(e->y + 40 * isin(a), F(15), ARENA_HF - F(16));
}

/* Lay the tail out behind the head, .2 units per segment, as the PC does at
 * spawn time. */
static void snake_tail_reset(Enemy *e)
{
	SnakeTail *t = &tails[e->a0];
	int bx = fsin(e->angle), by = -fcos(e->angle);   /* (0, -1) rotated */
	for (int age = 0; age < SNAKE_HIST; age++) {
		int k = (age / SNAKE_LAG + 1) * F(.2);
		int slot = (SNAKE_HIST - age) % SNAKE_HIST;
		t->hx[slot] = e->x + fmul(bx, k);
		t->hy[slot] = e->y + fmul(by, k);
		t->ha[slot] = (int16_t) wrap_angle(e->angle);
	}
	e->a1 = 0;
}

/* Where this frame's segments are, from the head history. */
static void snake_tail_update(const Enemy *e)
{
	SnakeTail *t = &tails[e->a0];
	int x0 = 0x7fffffff, y0 = 0x7fffffff, x1 = -x0, y1 = -y0;
	for (int i = 0; i < SNAKE_SEGMENTS; i++) {
		int slot = e->a1 - i * SNAKE_LAG;
		if (slot < 0)
			slot += SNAKE_HIST;
		int x = t->hx[slot], y = t->hy[slot];
		t->sx[i] = x;
		t->sy[i] = y;
		t->sa[i] = t->ha[slot];
		if (x < x0) x0 = x;
		if (x > x1) x1 = x;
		if (y < y0) y0 = y;
		if (y > y1) y1 = y;
	}
	t->x0 = x0; t->y0 = y0; t->x1 = x1; t->y1 = y1;
}

/* Segment of snake e within r of (x, y), or -1. */
static int snake_tail_hit(const Enemy *e, int x, int y, int r)
{
	const SnakeTail *t = &tails[e->a0];
	int reach = r + SEG_RADIUS;
	if (x < t->x0 - reach || x > t->x1 + reach || y < t->y0 - reach || y > t->y1 + reach)
		return -1;
	int lim = sq6(reach);
	for (int i = 0; i < SNAKE_SEGMENTS; i++)
		if (dist2(t->sx[i] - x, t->sy[i] - y) < lim)
			return i;
	return -1;
}

int enemy_spawn(int type, int x, int y, int wave)
{
	const TypeInfo *t = &types[type];
	Enemy *e = 0;
	int idx = -1;
	for (int i = t->pool_start; i < t->pool_start + t->pool_count; i++)
		if (enemies[i].state == ST_INACTIVE) { e = &enemies[i]; idx = i; break; }
	if (!e)
		return -1;

	if (!listed[idx]) {
		listed[idx] = 1;
		active[num_active++] = idx;
	}
	*e = (Enemy) { 0 };
	e->type  = type;
	e->state = ST_SPAWNING;
	e->timer = t->spawn_time;
	e->wave  = wave;
	e->x = x;
	e->y = y;
	arena_clamp(&e->x, &e->y, t->radius);
	e->hx = e->x;
	e->hy = e->y;
	e->sx = e->sy = t->scale;
	e->aggr = ONE;

	switch (type) {
	case EN_WANDERER:
		e->flipped = rnd() & 1;
		e->a0  = rnd_fixed(TWO_PI);
		e->rot = e->flipped ? -F(.12) : F(.12);
		break;
	case EN_WEAVER:
		e->rot = -F(.06);
		break;
	case EN_MAYFLY:
		e->a0 = rnd_fixed(15) + 1;
		e->a1 = 1;
		break;
	case EN_SNAKE:
		e->angle = rnd_fixed(TWO_PI);
		e->a0 = idx - START_SNAKE;
		snake_new_target(e);
		snake_tail_reset(e);
		snake_tail_update(e);
		break;
	case EN_BLACKHOLE:
		e->a1 = F(1.5);
		e->a5 = rnd_fixed(ONE);
		e->a6 = 150;
		break;
	case EN_REPULSOR:
		e->angle = rnd_fixed(TWO_PI);
		e->a3 = 0;
		e->a4 = -F(2);
		e->a5 = -F(4);
		break;
	case EN_PROTON:
		e->dx = rnd_signed(F(2));
		e->dy = rnd_signed(F(2));
		break;
	}

	static const int8_t spawn_sfx[] = {
		[EN_WANDERER] = SFX_SPAWN1, [EN_GRUNT] = SFX_SPAWN4, [EN_SPINNER] = SFX_SPAWN2,
		[EN_TINYSPINNER] = -1, [EN_WEAVER] = SFX_SPAWN3, [EN_MAYFLY] = -1,
		[EN_SNAKE] = SFX_SPAWN6, [EN_BLACKHOLE] = SFX_SPAWN5, [EN_REPULSOR] = SFX_SPAWN1,
		[EN_PROTON] = -1,
	};
	if (spawn_sfx[type] >= 0)
		sound_play_at(spawn_sfx[type], e->x);
	return idx;
}

/* ------------------------------------------------------------------------ */
/* Explosions                                                               */

/* Where a model is drawn: position, rotation, scale. */
typedef struct {
	const Model *m;
	int x, y;
	int angle;
	int sx, sy;
	int flipped;
} Pose;

static inline Pose enemy_pose(const Enemy *e)
{
	return (Pose) { types[e->type].model, e->hx, e->hy, e->angle, e->sx, e->sy, e->flipped };
}

/* World-space vertex i of a posed model. */
static void pose_vertex(const Pose *p, int i, int c, int s, int *wx, int *wy)
{
	int lx = p->m->v[i][0], ly = p->m->v[i][1];
	if (p->flipped) { int t = lx; lx = ly; ly = t; }
	lx = fmul(lx, p->sx);
	ly = fmul(ly, p->sy);
	rotate2d(&lx, &ly, c, s);
	*wx = p->x + lx;
	*wy = p->y + ly;
}

/* Break a model into line fragments (enemies::explodeEntity). */
static void explode_pose(const Pose *p, uint32_t rgb, int drift_x, int drift_y)
{
	const Model *m = p->m;
	int c = fcos(p->angle), s = fsin(p->angle);

	/* pen * 1.5, clamped */
	uint32_t r = imin(255, ((rgb & 0xff) * 3) >> 1);
	uint32_t g = imin(255, (((rgb >> 8) & 0xff) * 3) >> 1);
	uint32_t b = imin(255, (((rgb >> 16) & 0xff) * 3) >> 1);
	rgb = RGB(r, g, b);

	for (int i = 0; i < m->nedges; i++) {
		Frag *f;
		int most = shed_load ? MAX_FRAGS / 2 : MAX_FRAGS;
		if (num_frags < most) {
			f = &frags[num_frags++];
		} else {
			frag_next = (frag_next + 1) % most;
			f = &frags[frag_next];
		}

		int x0, y0, x1, y1;
		pose_vertex(p, m->e[i][0], c, s, &x0, &y0);
		pose_vertex(p, m->e[i][1], c, s, &x1, &y1);
		f->x  = (x0 + x1) >> 1;
		f->y  = (y0 + y1) >> 1;
		f->hx = x0 - f->x;
		f->hy = y0 - f->y;

		/* Fly outwards from the centre, +-1 rad, at 0.5 units a frame. */
		int ux, uy;
		if (!vec_unit((f->x - p->x) << 4, (f->y - p->y) << 4, &ux, &uy)) {
			int a = rnd() & 4095;
			ux = icos(a);
			uy = isin(a);
		}
		int var = rnd_signed(F(1));
		rotate2d(&ux, &uy, fcos(var), fsin(var));
		f->vx = (ux >> 1) + drift_x / 10;
		f->vy = (uy >> 1) + drift_y / 10;

		int rot = rnd_signed(F(.4));
		f->c = fcos(rot);
		f->s = fsin(rot);
		f->alpha = F(5);
		f->ttl = 100;
		f->rgb = rgb;
	}
}

static void explode(Enemy *e)
{
	Pose p = enemy_pose(e);
	explode_pose(&p, types[e->type].rgb, e->dx, e->dy);
}

static void frags_update(void)
{
	for (int i = 0; i < num_frags; ) {
		Frag *f = &frags[i];
		f->alpha = (f->alpha * 3686) >> FX;   /* 0.9 */
		if (--f->ttl <= 0 || f->alpha < 40) {
			*f = frags[--num_frags];          /* run the moved one next */
			continue;
		}
		i++;
		f->vx = (f->vx * 4035) >> FX;         /* 0.985 */
		f->vy = (f->vy * 4035) >> FX;
		f->x += f->vx;
		f->y += f->vy;
		int hit = arena_clamp(&f->x, &f->y, F(1));
		if (hit & 1) f->vx = -f->vx;
		if (hit & 2) f->vy = -f->vy;
		rotate2d(&f->hx, &f->hy, f->c, f->s);
	}
}

static void frags_draw(void)
{
	for (int i = 0; i < num_frags; i++) {
		const Frag *f = &frags[i];
		int k = imin(256, f->alpha >> 4);
		int sx, sy;
		project(f->x, f->y, &sx, &sy);
		if (sx < -16 || sx > SCREEN_W + 16 || sy < -16 || sy > SCREEN_H + 16)
			continue;
		int hx = span_x(f->hx), hy = span_y(f->hy);
		gfx_line(Z_ENEMIES, sx + hx, sy + hy, sx - hx, sy - hy, rgb_scale(f->rgb, k));
	}
}

/* ------------------------------------------------------------------------ */
/* Hits                                                                     */

static void enemy_spawn_tiny(int x, int y, int vx, int vy)
{
	int i = enemy_spawn(EN_TINYSPINNER, x, y, 0);
	if (i < 0)
		return;
	Enemy *e = &enemies[i];
	e->timer = types[EN_TINYSPINNER].spawn_time;
	e->dx = (vx * 14) / 10;
	e->dy = (vy * 14) / 10;
}

/* ------------------------------------------------------------------------ */
/* Black holes                                                              */

/* Hit radius (getRadius): 2.5 until shot; then it throbs and grows with
 * strength, and is twice the drawn ring. */
static int hole_draw_radius(const Enemy *e)
{
	if (!e->a0)
		return F(2.5);
	int r = F(2.5) + fmul(fsin(e->a4), F(.2));
	return fmul(r, e->a1 + e->a2 / 10);
}
static int hole_radius(const Enemy *e) { return e->a0 ? hole_draw_radius(e) * 2 : F(2.5); }

static void hole_feed(Enemy *e, int points)
{
	e->a6 += points * 2;
	e->a1 += F(.06);
	e->a3 += F(.14);
}

static void hole_destroy(Enemy *e, int points)
{
	uint32_t c = types[EN_BLACKHOLE].rgb;
	if (points) {
		player_add_kill(points, e->x, e->y, c);
		sound_play_at(SFX_WELL_DEAD, e->x);
	}
	emit(e->x, e->y, 0, 0, 0, F(0.5), F(2.0), 50, 40, c);
	emit(e->x, e->y, 0, 0, 0, F(0.1), F(0.6), 20, 60, c);
	grid_push(e->x, e->y, F(50), F(3.5));
	e->state = ST_INACTIVE;
	e->wave  = 0;
}

/* Too much food: burst into 20 protons. */
static void hole_burst(Enemy *e)
{
	for (int i = 0; i < 20; i++) {
		int a = rnd() & 4095, d = rnd_fixed(10);
		enemy_spawn(EN_PROTON, e->x + d * icos(a), e->y + d * isin(a), 0);
	}
	sound_play_at(SFX_WELL_EXPLODE, e->x);
	hole_destroy(e, 0);
}

/* Shot by a missile (entityBlackHole::hit). */
static void hole_shot(Enemy *e)
{
	sound_play_at(SFX_WELL_HIT, e->x);
	if (e->a0) {
		e->a1 = (e->a1 * 4014) >> FX;   /* * .98 */
		if (e->a1 < F(.7)) {
			hole_destroy(e, e->a6);
			return;
		}
	} else {
		e->a0 = 1;
		e->a2 = F(1.6);
		e->a3 = 0;
	}

	/* A ring of white sparks flying out from the edge. */
	int r = hole_draw_radius(e) + F(1);
	for (int i = 0; i < 24; i++) {
		int a = rnd() & 4095;
		int ux = icos(a), uy = isin(a);
		emit(e->x + fmul(ux, r), e->y + fmul(uy, r), ux, uy, 0, F(1.0), F(1.0), 1, 25,
		     RGB(255, 255, 255));
	}
	e->a2 -= F(.2);
}

/* ------------------------------------------------------------------------ */

static void snake_die(Enemy *e)
{
	SnakeTail *t = &tails[e->a0];
	for (int i = 0; i < SNAKE_SEGMENTS; i++) {
		Pose p = { &m_segment, t->sx[i], t->sy[i], t->sa[i], seg_width[i], SEG_HEIGHT, 0 };
		explode_pose(&p, SEG_RGB, 0, 0);
		if ((i & 3) == 0)
			emit(p.x, p.y, 0, 0, 0, F(0.3), F(0.9), 3, 40, SEG_RGB);
	}
}

static void enemy_hit(Enemy *e, int how, int hvx, int hvy)
{
	if (e->type == EN_BLACKHOLE) {
		/* A bomb, the player's shield or the player dying. */
		hole_destroy(e, 0);
		return;
	}

	if (how == KILL_MISSILE)
		player_add_kill(types[e->type].score, e->hx, e->hy, types[e->type].rgb);
	if (how == KILL_MISSILE || (how == KILL_OTHER && player.state == ST_RUNNING))
		sound_play_at(SFX_ENEMY_HIT, e->hx);

	explode(e);
	if (e->type == EN_SNAKE)
		snake_die(e);
	e->timer = types[e->type].destroy_time;
	e->state = e->timer ? ST_DESTROYED : ST_INACTIVE;
	e->wave  = 0;

	/* A spinner shot by a missile splits in two, either side of the line
	 * to the player, 12 units out. */
	if (e->type == EN_SPINNER && how == KILL_MISSILE) {
		int ux, uy;
		vec_unit(player.x - e->x, player.y - e->y, &ux, &uy);
		int px = -uy * 12, py = ux * 12;
		enemy_spawn_tiny(e->x + px, e->y + py, hvx, hvy);
		enemy_spawn_tiny(e->x - px, e->y - py, hvx, hvy);
	}
}

/* Running black hole or snake tail within r of (x, y): returns the enemy
 * index, with *tail set if it was a snake's tail. -1 if none. */
static int num_specials;   /* black holes and snakes in use */
static int find_hit_special(int x, int y, int r, int *tail)
{
	*tail = 0;
	if (!num_specials)
		return -1;
	for (int i = START_BLACKHOLE; i < START_BLACKHOLE + POOL_BLACKHOLE; i++) {
		const Enemy *e = &enemies[i];
		if (e->state == ST_RUNNING && dist2(e->x - x, e->y - y) < sq6(r + hole_radius(e)))
			return i;
	}
	for (int i = START_SNAKE; i < START_SNAKE + POOL_SNAKE; i++) {
		const Enemy *e = &enemies[i];
		if (e->state == ST_RUNNING && snake_tail_hit(e, x, y, r) >= 0) {
			*tail = 1;
			return i;
		}
	}
	return -1;
}

void enemies_bullets_collide(void)
{
	for (int i = 0; i < MAX_BULLETS; i++) {
		Bullet *b = &bullets[i];
		if (!b->alive)
			continue;
		int hit = find_hit(b->x, b->y, F(1));
		if (hit >= 0) {
			b->alive = 0;
			enemy_hit(&enemies[hit], KILL_MISSILE, b->vx, b->vy);
			continue;
		}
		int tail;
		hit = find_hit_special(b->x, b->y, F(1), &tail);
		if (hit >= 0) {
			b->alive = 0;              /* snake tails just soak up missiles */
			if (enemies[hit].type == EN_BLACKHOLE)
				hole_shot(&enemies[hit]);
		}
	}
}

void enemies_destroy_all(int except)
{
	FOR_ACTIVE(i) {
		Enemy *e = &enemies[i];
		if (i != except && (e->state == ST_SPAWNING || e->state == ST_RUNNING))
			enemy_hit(e, KILL_OTHER, 0, 0);
	}
}

void enemies_player_collide(void)
{
	if (player.state != ST_RUNNING)
		return;
	int hit = find_hit(player.x, player.y, F(1.5));   /* PC: player radius * .75 */
	if (hit < 0) {
		int tail;   /* touching a snake's tail counts as touching the snake */
		hit = find_hit_special(player.x, player.y, F(1.5), &tail);
	}
	if (hit < 0)
		return;

	Enemy *e = &enemies[hit];
	if (player_shielded()) {
		enemy_hit(e, KILL_OTHER, 0, 0);
		return;
	}

	/* The enemy that got you blinks; everything else blows up. */
	player_kill();
	e->state = ST_INDICATING;
	e->timer = 75;
	e->wave  = 0;
	enemies_destroy_all(hit);
}

void enemies_bomb(int x, int y, int r_inner, int r_outer)
{
	int in2 = r_inner > 0 ? sq6(r_inner) : 0;
	int out2 = sq6(r_outer);
	FOR_ACTIVE(i) {
		Enemy *e = &enemies[i];
		if (e->state != ST_SPAWNING && e->state != ST_RUNNING)
			continue;
		int d2 = dist2(e->x - x, e->y - y);
		if (d2 > in2 && d2 < out2)
			enemy_hit(e, KILL_BOMB, 0, 0);
	}
}

/* ------------------------------------------------------------------------ */
/* Behaviour                                                                */

/* Live bullets and their directions, gathered once a frame for weavers. */
static int bullet_ux[MAX_BULLETS], bullet_uy[MAX_BULLETS];
static uint8_t live_bullets[MAX_BULLETS];
static int     num_live_bullets;

static inline void seek(Enemy *e, int tx, int ty, int accel)
{
	int ux, uy;
	vec_unit(tx - e->x, ty - e->y, &ux, &uy);
	e->vx += fmul(ux, accel);
	e->vy += fmul(uy, accel);
}

static inline void limit(Enemy *e, int max, int drag)
{
	clamp2d(&e->vx, &e->vy, fmul(max, e->aggr));
	e->vx = (e->vx * drag) >> FX;
	e->vy = (e->vy * drag) >> FX;
}

static void run_grunt(Enemy *e)
{
	seek(e, player.x, player.y, F(.01));
	limit(e, F(.3), 4055);                        /* * .99 */
	e->anim = wrap_angle(e->anim + F(.07));
	int s = fsin(e->anim);
	e->sx = F(2)   + fmul(s, F(.4));
	e->sy = F(2.5) - fmul(s, F(.4));
}

static void run_wanderer(Enemy *e)
{
	if ((rnd() % 40) == 0)
		e->a0 = wrap_angle(e->a0 + rnd_signed(F(.75)));
	e->vx += fmul(fcos(e->a0), F(.016));          /* .8 * .02 */
	e->vy += fmul(fsin(e->a0), F(.016));
	clamp2d(&e->vx, &e->vy, F(.2));               /* no aggression */
	e->vx = (e->vx * 4014) >> FX;                 /* * .98 */
	e->vy = (e->vy * 4014) >> FX;

	int x = e->x, y = e->y;
	if (arena_clamp(&x, &y, types[EN_WANDERER].radius * 2))
		e->a0 = rnd_fixed(TWO_PI);
}

static void run_weaver(Enemy *e)
{
	/* Dodge missiles heading for us (within 1 rad of the missile's course
	 * and closer than 25 units) by stepping sideways, away from the player. */
	int away_x = 0, away_y = 0, have_away = 0;
	/* While shedding load, each missile is looked at every other step and
	 * pushes twice as hard. */
	int step = shed_load ? 2 : 1;
	for (int n = shed_load ? frame_count & 1 : 0; n < num_live_bullets; n += step) {
		int i = live_bullets[n];
		const Bullet *b = &bullets[i];
		int wx = e->x - b->x, wy = e->y - b->y;
		if (iabs(wx) > F(25) || iabs(wy) > F(25))
			continue;
		int d2 = dist2(wx, wy);
		if (d2 >= sq6(F(25)) || d2 == 0)
			continue;
		int len = SquareRoot0(d2) << 6;
		/* 26.6 * 26.6 = 20.12 */
		int dot = (wx >> 6) * (bullet_ux[i] >> 6) + (wy >> 6) * (bullet_uy[i] >> 6);
		if (dot < fmul(len, 2213))                    /* cos(1 rad) */
			continue;

		if (!have_away) {
			vec_unit(e->x - player.x, e->y - player.y, &away_x, &away_y);
			have_away = 1;
		}
		int cross = (bullet_ux[i] >> 6) * (wy >> 6) - (bullet_uy[i] >> 6) * (wx >> 6);
		int side = cross > 0 ? 1 : -1;
		/* (.8, +-1.1) clamped to .06 = (.0353, +-.0485) in the away frame */
		e->dx += (fmul(away_x, 145) + side * fmul(-away_y, 199)) * step;
		e->dy += (fmul(away_y, 145) + side * fmul( away_x, 199)) * step;
	}

	seek(e, player.x, player.y, F(.05));
	limit(e, F(.4), 3891);                        /* * .95 */
}

static void run_spinner(Enemy *e)
{
	seek(e, player.x, player.y, F(.2));
	limit(e, F(.4), 3686);                        /* * .9 */
	e->anim = wrap_angle(e->anim + F(.12));
	e->angle = fmul(fsin(e->anim), F(.5));
}

static void run_tiny(Enemy *e)
{
	seek(e, player.x, player.y, F(.02));
	limit(e, F(.2), 3686);
	e->anim = wrap_angle(e->anim + F(.12));
	e->hx = clampi(e->x + 5 * fcos(e->anim), 0, ARENA_WF);
	e->hy = clampi(e->y + 5 * fsin(e->anim), 0, ARENA_HF);
	e->angle = e->anim * 2;
}

static void run_mayfly(Enemy *e)
{
	if (--e->a0 <= 0) {
		e->a0 = 15;
		e->a1 = -e->a1;
		e->a2 = player.x + rnd_signed(F(15));
		e->a3 = player.y + rnd_signed(F(15));
	}
	int desired = F(1.2) * e->a1;
	e->rot += fmul(desired - e->angle, F(.03));
	e->rot = (e->rot * 3686) >> FX;

	seek(e, e->a2, e->a3, F(.5));
	limit(e, F(.45), 3686);
}

/* Snake head (entitySnake::run): steer towards a wandering target, always
 * thrusting forwards. The tail follows the head's history. */
static void run_snake(Enemy *e)
{
	if (approx_len((e->a2 - e->x) >> 6, (e->a3 - e->y) >> 6) < (10 << 6))
		snake_new_target(e);

	/* The PC compares the raw angles without wrapping them; so does this. */
	int diff = fatan2(e->a3 - e->y, e->a2 - e->x) - HALF_PI;
	if (iabs(diff) > F(.1)) {
		if (e->angle < diff)
			e->rot += F(.005);
		else if (e->angle > diff)
			e->rot -= F(.005);
	}
	e->rot = (e->rot * 4014) >> FX;               /* * .98 */
	e->rot = clampi(e->rot, -F(2), F(2));

	e->vx -= fsin(e->angle);                      /* (0, 1) rotated */
	e->vy += fcos(e->angle);
	clamp2d(&e->vx, &e->vy, F(.6));
	e->vx = (e->vx * 3891) >> FX;                 /* * .95 */
	e->vy = (e->vy * 3891) >> FX;

	/* Record where the head is before it moves: the first segment sits
	 * there. */
	SnakeTail *t = &tails[e->a0];
	if (++e->a1 >= SNAKE_HIST)
		e->a1 = 0;
	t->hx[e->a1] = e->x;
	t->hy[e->a1] = e->y;
	t->ha[e->a1] = (int16_t) wrap_angle(e->angle);
}

/* The black hole's pull on the grid and particles: a slow throb between
 * .5 and 1.25 (entityBlackHole::run). Advances the throb. */
static int hole_throb(Enemy *e)
{
	int s = fsin(e->a5);
	e->a5 = wrap_angle(e->a5 + (iabs(s) > F(.7) ? F(.2) : F(.04)));
	if (s > 0)
		s >>= 1;
	return ((s + ONE) >> 1) + F(.5);
}

static void run_blackhole(Enemy *e)
{
	e->a4 = wrap_angle(e->a4 + (e->a0 ? e->a1 >> 1 : F(.5)));

	clamp2d(&e->vx, &e->vy, F(.2));
	e->vx = (e->vx * 3932) >> FX;                 /* * .96 */
	e->vy = (e->vy * 3932) >> FX;
	clamp2d(&e->dx, &e->dy, F(.8));

	if (e->a0) {
		/* Grows stronger on its own, and bursts past 2.3. */
		e->a1 += 1 + ((frame_count & 3) == 0);    /* +.0003 */
		if (e->a1 > F(2.3)) {
			hole_burst(e);
			return;
		}

		/* Wobble from being shot or fed. */
		if (e->a2 > 0)      e->a3 -= F(.01);
		else if (e->a2 < 0) e->a3 += F(.01);
		e->a3 = (e->a3 * 3891) >> FX;
		e->a2 += e->a3;
		e->a2 = (e->a2 * 3891) >> FX;

		/* Suck the grid in: PC strength -15 to -37.5 over radius 6. Wider
		 * here because the grid is 4 times coarser. */
		int throb = hole_throb(e);
		grid_push(e->x, e->y, F(8), -fmul(throb, F(1.9)));

		/* Sparks of random colours drifting around it. */
		if ((rnd() % 5) < 3) {
			int a = rnd() & 4095;
			int r = rnd_fixed(hole_draw_radius(e) * 8 >> FX) * ONE;
			uint32_t c = RGB(rnd() & 255, rnd() & 255, rnd() & 255);
			emit(e->x + fmul(icos(a), r), e->y + fmul(isin(a), r), 0, 0, 0,
			     F(.05), F(.1), 1, 90, c);
		}
	}

	/* Drift towards the player. */
	int ux, uy;
	vec_unit(player.x - e->x, player.y - e->y, &ux, &uy);
	e->vx += fmul(ux, F(.002));
	e->vy += fmul(uy, F(.002));
	e->vx = (e->vx * 4014) >> FX;                 /* * .98 */
	e->vy = (e->vy * 4014) >> FX;
}

/* Repulsor (entityRepulsor::run): turn to face the player, charge, and
 * pause to rethink when the player slips more than 60 degrees aside.
 * Raises its shield when a missile comes within 40 units. */
enum { REP_AIMING, REP_CHARGING, REP_THINKING };

static void run_repulsor(Enemy *e)
{
	e->a2 = 0;
	for (int i = 0; i < MAX_BULLETS; i++) {
		const Bullet *b = &bullets[i];
		if (b->alive && approx_len((b->x - e->x) >> 6, (b->y - e->y) >> 6) < (40 << 6)) {
			e->a2 = 1;
			break;
		}
	}
	if (e->a2) {
		/* The PC advances the shield lines twice a frame while they're up. */
		int *v[3] = { &e->a3, &e->a4, &e->a5 };
		for (int i = 0; i < 3; i++) {
			*v[i] += F(.2);
			if (*v[i] >= F(6))
				*v[i] -= F(6);
		}
	} else {
		e->a3 = F(.1);
		e->a4 = -F(1.9);
		e->a5 = -F(3.9);
	}

	int target = fatan2(player.y - e->y, player.x - e->x) - HALF_PI;
	int diff = diff_angle(e->angle, target);

	switch (e->a0) {
	case REP_CHARGING:
		e->vx -= fmul(fsin(e->angle), F(.07));
		e->vy += fmul(fcos(e->angle), F(.07));
		if (iabs(diff) > F(1.0472) && --e->a1 <= 0) {   /* 60 degrees */
			e->a0 = REP_THINKING;
			e->a1 = 10;
		}
		e->angle -= fmul(diff, F(.035));
		break;
	case REP_AIMING:
		if (iabs(diff) < F(.2)) {
			e->a0 = REP_CHARGING;
			e->a1 = 20;
		} else {
			e->angle -= fmul(diff, F(.05));
		}
		break;
	default:
		if (--e->a1 <= 0)
			e->a0 = REP_AIMING;
		break;
	}
	e->vx = (e->vx * 3891) >> FX;                 /* * .95 */
	e->vy = (e->vy * 3891) >> FX;
}

static void run_proton(Enemy *e)
{
	int ux, uy;
	vec_unit(player.x - e->x, player.y - e->y, &ux, &uy);
	e->vx += fmul(ux, F(.1));
	e->vy += fmul(uy, F(.1));
	clamp2d(&e->vx, &e->vy, fmul(F(.6), e->aggr));
}

static int aggr_step;   /* frame_count % 5 != 0, worked out once a frame */

/* entity::run: movement, arena bounds, drift decay. */
static void entity_run(Enemy *e)
{
	e->aggr += aggr_step;                                /* ~ +.0002 a frame */

	e->x += e->vx + e->dx;
	e->y += e->vy + e->dy;

	/* PC uses fmodf, which keeps the sign: mayflies swing around 0. */
	e->angle += e->rot;
	if (e->angle >= TWO_PI)  e->angle -= TWO_PI;
	if (e->angle <= -TWO_PI) e->angle += TWO_PI;

	int hit = arena_clamp(&e->x, &e->y, types[e->type].radius);
	if (hit) {
		switch (e->type) {
		case EN_WANDERER: case EN_BLACKHOLE: case EN_PROTON:   /* bounce */
			if (hit & 1) e->vx = -e->vx;
			if (hit & 2) e->vy = -e->vy;
			break;
		case EN_REPULSOR:                                      /* bounce, slowed */
			e->vx = (hit & 1) ? -e->vx >> 1 : e->vx >> 1;
			e->vy = (hit & 2) ? -e->vy >> 1 : e->vy >> 1;
			break;
		}
	}
	e->dx = (e->dx * 3891) >> FX;                 /* * .95 */
	e->dy = (e->dy * 3891) >> FX;

	if (e->type != EN_TINYSPINNER) {
		e->hx = e->x;
		e->hy = e->y;
	}
}

static void enemy_run(Enemy *e)
{
	switch (e->type) {
	case EN_GRUNT:       run_grunt(e);    break;
	case EN_WANDERER:    run_wanderer(e); break;
	case EN_WEAVER:      run_weaver(e);   break;
	case EN_SPINNER:     run_spinner(e);  break;
	case EN_TINYSPINNER: run_tiny(e);     break;
	case EN_MAYFLY:      run_mayfly(e);   break;
	case EN_SNAKE:       run_snake(e);    break;
	case EN_REPULSOR:    run_repulsor(e); break;
	case EN_PROTON:      run_proton(e);   break;
	case EN_BLACKHOLE:
		run_blackhole(e);
		if (e->state != ST_RUNNING)
			return;   /* burst */
		break;
	}
	entity_run(e);

	if (e->type == EN_BLACKHOLE) {
		/* Keep the whole (grown) hole on the grid, bouncing. */
		int hit = arena_clamp(&e->x, &e->y, hole_radius(e));
		if (hit & 1) e->vx = -e->vx;
		if (hit & 2) e->vy = -e->vy;
		e->hx = e->x;
		e->hy = e->y;
	}
}

/* Push overlapping enemies apart (enemies::run).
 *
 * The PC checks every enemy against every other and moves each one .02
 * units away from anything it overlaps. Here each overlapping pair is found
 * once, through the buckets, and both enemies are pushed. A dense clump is
 * what costs the most, so the inner loop works on small cached copies
 * (positions in 26.6, radius) and uses a cheap length estimate in place of a
 * square root. */
static int16_t sep_x[MAX_ENEMIES], sep_y[MAX_ENEMIES], sep_r[MAX_ENEMIES];
static int     sep_px[MAX_ENEMIES], sep_py[MAX_ENEMIES];

static int sep_shift = 8;   /* 7 doubles the push, for every other frame */

static inline void sep_pair(int i, int j)
{
	int dx = sep_x[i] - sep_x[j], dy = sep_y[i] - sep_y[j];
	int rr = sep_r[i] + sep_r[j];
	if (iabs(dx) >= rr || iabs(dy) >= rr)
		return;
	int d2 = dx * dx + dy * dy;
	if (d2 >= rr * rr)
		return;
	int ax = iabs(dx), ay = iabs(dy);
	/* max + 3/8 min: within 7% of the true length. */
	int len = ax > ay ? ax + ((ay * 3) >> 3) : ay + ((ax * 3) >> 3);
	if (len == 0)
		return;
	int k = (F(.02) << 8) / len;   /* push = dx * .02 / len, in 20.12 */
	int px = (dx * k) >> sep_shift, py = (dy * k) >> sep_shift;
	sep_px[i] += px; sep_py[i] += py;
	sep_px[j] -= px; sep_py[j] -= py;
}

static void separate(void)
{
	if (!num_bucketed)
		return;
	/* While frames run long, push apart every other frame, twice as hard. */
	sep_shift = shed_load ? 7 : 8;
	if (shed_load && (frame_count & 1))
		return;
	for (int k = 0; k < num_bucketed; k++) {
		int i = bucketed[k];
		const Enemy *e = &enemies[i];
		sep_x[i] = e->hx >> 6;
		sep_y[i] = e->hy >> 6;
		sep_r[i] = types[e->type].radius >> 6;
		sep_px[i] = sep_py[i] = 0;
	}

	/* Pairs within a cell, then with the four neighbours ahead of it. */
	static const int8_t nb[4][2] = { {1, 0}, {-1, 1}, {0, 1}, {1, 1} };
	for (int cy = 0; cy < CELLS_Y; cy++)
		for (int cx = 0; cx < CELLS_X; cx++) {
			int head = bucket[cy][cx];
			if (head < 0)
				continue;
			for (int i = head; i >= 0; i = bucket_next[i])
				for (int j = bucket_next[i]; j >= 0; j = bucket_next[j])
					sep_pair(i, j);
			for (int n = 0; n < 4; n++) {
				int ox = cx + nb[n][0], oy = cy + nb[n][1];
				if (ox < 0 || ox >= CELLS_X || oy >= CELLS_Y)
					continue;
				int other = bucket[oy][ox];
				if (other < 0)
					continue;
				for (int i = head; i >= 0; i = bucket_next[i])
					for (int j = other; j >= 0; j = bucket_next[j])
						sep_pair(i, j);
			}
		}

	for (int k = 0; k < num_bucketed; k++) {
		int i = bucketed[k];
		enemies[i].x += sep_px[i];
		enemies[i].y += sep_py[i];
	}
}

/* ------------------------------------------------------------------------ */
/* Black hole gravity (blackholes::run)                                     */

/* k / max(d, r)^2 in 20.12, for d and r in 26.6. */
static inline int inverse_square(int k, int d6, int r6)
{
	int d = imax(d6, imax(r6, 64));
	return (k << 6) / ((d * d) >> 6);
}

static void hole_gravity(int i, int steps)
{
	Enemy *h = &enemies[i];
	int R = hole_radius(h), R6 = R >> 6;

	/* The ship. */
	if (player.state == ST_RUNNING) {
		int dx6 = (h->x - player.x) >> 6, dy6 = (h->y - player.y) >> 6;
		int d6 = approx_len(dx6, dy6);
		if (d6 >= R6 && d6 > 0) {
			int f = inverse_square(F(2.4), d6, R6) * steps;
			player.dx += (dx6 * f) / d6;
			player.dy += (dy6 * f) / d6;
		}
	}

	FOR_ACTIVE(j) {
		Enemy *e = &enemies[j];
		if (j == i || e->state != ST_RUNNING)
			continue;
		int dx6 = (h->x - e->x) >> 6, dy6 = (h->y - e->y) >> 6;   /* towards the hole */
		if (iabs(dx6) > (40 << 6) || iabs(dy6) > (40 << 6))
			continue;   /* pull under .01: not worth the divides */
		int d6 = approx_len(dx6, dy6);
		if (d6 == 0)
			d6 = 1;
		int ux = (dx6 << FX) / d6, uy = (dy6 << FX) / d6;

		if (e->type == EN_BLACKHOLE) {
			if (d6 < (6 << 6)) {
				/* Two holes this close merge into one. */
				h->x = (h->x + e->x) >> 1;
				h->y = (h->y + e->y) >> 1;
				h->a1 = imax(h->a1, e->a1);
				hole_feed(h, e->a6);
				hole_feed(h, 0);
				hole_destroy(e, 0);
				continue;
			}
			if (d6 < ((R + hole_radius(e)) >> 6)) {
				/* Too close: push the other one away. */
				int f = inverse_square(F(6), d6, R6) * steps;
				e->dx -= fmul(ux, f);
				e->dy -= fmul(uy, f);
			}
		}

		if (d6 < ((R + types[e->type].radius) >> 6)) {
			/* An active hole shoves itself off anything it overlaps. */
			h->vx += fmul(ux, F(.2));
			h->vy += fmul(uy, F(.2));
		}

		if (d6 < R6) {
			/* Swallowed. */
			h->dx += e->dx >> 2;
			h->dy += e->dy >> 2;
			if (e->type == EN_BLACKHOLE) {
				e->a0 = 1;          /* wakes the other hole up */
				e->a2 = F(2);
				e->a3 = 0;
				grid_push(e->x, e->y, F(20), F(.5));
			} else {
				enemy_hit(e, KILL_OTHER, 0, 0);
			}
			hole_feed(h, types[e->type].score);
			grid_push(h->x, h->y, F(30), F(1.2));
		} else {
			/* Pull, curving slightly (+.4 rad). */
			int f = inverse_square(F(16), d6, R6) * steps;
			int gx = fmul(ux, f), gy = fmul(uy, f);
			rotate2d(&gx, &gy, 3773, 1595);
			e->dx += gx;
			e->dy += gy;
		}
	}
}

/* The looping sounds: black hole hum (faster as it grows, and an alert
 * when it's about to burst), repulsor charge and the mayfly buzz. */
static void sounds_update(void)
{
	int strength = 0;
	for (int i = START_BLACKHOLE; i < START_BLACKHOLE + POOL_BLACKHOLE; i++) {
		const Enemy *h = &enemies[i];
		if (h->state == ST_RUNNING && h->a0 && h->a1 > strength)
			strength = h->a1;
	}
	if (strength > F(2.2) && (frame_count & 31) == 0)
		sound_play(SFX_WELL_ALERT);
	sound_loop(LOOP_HUM, strength ? SFX_WELL_HUM : -1,
	           clampi(fmul(strength, F(.6)), F(.7), F(1.6)));

	int charging = 0;
	for (int i = START_REPULSOR; i < START_REPULSOR + POOL_REPULSOR; i++)
		if (enemies[i].state == ST_RUNNING && enemies[i].a0 == REP_CHARGING)
			charging = 1;
	sound_loop(LOOP_REPULSOR, charging ? SFX_REPULSOR : -1, ONE);
	sound_loop(LOOP_MAYFLIES, enemies_count(EN_MAYFLY) ? SFX_MAYFLIES : -1, ONE);
}

static void holes_update(void)
{
	num_holes = 0;
	for (int i = START_BLACKHOLE; i < START_BLACKHOLE + POOL_BLACKHOLE; i++) {
		Enemy *h = &enemies[i];
		if (h->state != ST_RUNNING || !h->a0)
			continue;
		/* While shedding load, each hole pulls every other step, twice as hard. */
		if (!shed_load)
			hole_gravity(i, 1);
		else if ((i ^ frame_count) & 1)
			hole_gravity(i, 2);
		if (h->state != ST_RUNNING)
			continue;
		Hole *o = &holes[num_holes++];
		o->x = h->x;
		o->y = h->y;
		o->r = hole_radius(h);
		/* The PC's particle pull is the grid attractor's strength, 15-37.5. */
		int s = fsin(h->a5);
		if (s > 0)
			s >>= 1;
		o->pull = fmul(((s + ONE) >> 1) + F(.5), F(30));
	}
}

/* Repulsor shields push a missile aside if it comes at the repulsor's face
 * within 25 units (entityRepulsor::repelEntity). Active black holes within
 * 20 units turn missiles heading at them away (entityPlayerMissile::run). */
void enemies_steer_bullet(Bullet *b)
{
	for (int i = START_REPULSOR; i < START_REPULSOR + POOL_REPULSOR; i++) {
		const Enemy *r = &enemies[i];
		if (r->state != ST_RUNNING || !r->a2)
			continue;
		int dx = b->x - r->x, dy = b->y - r->y;
		if (approx_len(dx >> 6, dy >> 6) >= (25 << 6))
			continue;
		int a = fatan2(dy, dx);
		int diff = diff_angle(r->angle + HALF_PI, a);
		if (iabs(diff) < F(.75)) {
			int k = diff > 0 ? F(.06) : -F(.06);
			b->dx += fmul(fsin(a), k);
			b->dy -= fmul(fcos(a), k);
		}
	}

	for (int i = 0; i < num_holes; i++) {
		const Hole *h = &holes[i];
		int dx = h->x - b->x, dy = h->y - b->y;
		if (approx_len(dx >> 6, dy >> 6) >= (20 << 6))
			continue;
		int diff = diff_angle(fatan2(dy, dx), fatan2(b->vy, b->vx));
		if (iabs(diff) < F(.8)) {
			int t = -diff / 10;
			rotate2d(&b->vx, &b->vy, fcos(t), fsin(t));
		}
	}
}

void enemies_update(void)
{
	active_build();
	aggr_step = (frame_count % 5) != 0;
	num_live_bullets = 0;
	if (enemies_count(EN_WEAVER))
		for (int i = 0; i < MAX_BULLETS; i++)
			if (bullets[i].alive) {
				vec_unit(bullets[i].vx << 4, bullets[i].vy << 4, &bullet_ux[i], &bullet_uy[i]);
				live_bullets[num_live_bullets++] = i;
			}

	FOR_ACTIVE(i) {
		Enemy *e = &enemies[i];
		switch (e->state) {
		case ST_SPAWNING:
			if (e->type == EN_TINYSPINNER) {
				/* Tiny spinners move while they spawn, twice as fast. */
				e->timer -= 2;
				enemy_run(e);
			} else {
				e->timer--;
			}
			if (e->timer <= 0)
				e->state = ST_RUNNING;
			break;
		case ST_RUNNING:
			enemy_run(e);
			break;
		case ST_DESTROYED: {
			uint32_t c = types[e->type].rgb;
			emit(e->hx, e->hy, 0, 0, 0, F(0.3), F(1.5), 5, 30, c);
			if (--e->timer <= 0)
				e->state = ST_INACTIVE;
			break;
		}
		case ST_INDICATING:
			if (--e->timer <= 0)
				e->state = ST_INACTIVE;
			break;
		}
	}

	num_specials = enemies_count(EN_BLACKHOLE) + enemies_count(EN_SNAKE);
	for (int i = START_SNAKE; i < START_SNAKE + POOL_SNAKE; i++) {
		int st = enemies[i].state;
		if (st == ST_SPAWNING || st == ST_RUNNING || st == ST_INDICATING)
			snake_tail_update(&enemies[i]);
	}
	holes_update();

	buckets_build();
	separate();
	frags_update();
	sounds_update();
}

/* ------------------------------------------------------------------------ */
/* Drawing                                                                  */

/* height > 0 in a 3D view: a solid that many world pixels tall. */
static void draw_pose_h(const Pose *p, uint32_t rgb, int height)
{
	const Model *m = p->m;
	int c = fcos(p->angle), s = fsin(p->angle);
	/* One scale-then-rotate matrix per model instead of per vertex. */
	int m00 = fmul(p->sx, c), m01 = -fmul(p->sy, s);
	int m10 = fmul(p->sx, s), m11 =  fmul(p->sy, c);
	if (p->flipped) {
		int t = m00; m00 = m01; m01 = t;
		t = m10; m10 = m11; m11 = t;
	}
	if (view_tilt || (view_3d && height > 0)) {
		int wx[16], wy[16];
		for (int i = 0; i < m->nverts; i++) {
			int lx = m->v[i][0], ly = m->v[i][1];
			wx[i] = p->x + ((lx * m00 + ly * m01) >> FX);
			wy[i] = p->y + ((lx * m10 + ly * m11) >> FX);
		}
		if (view_3d && height > 0) {
			gfx_solid(Z_ENEMIES, m->nverts, wx, wy, m->strips, m->e, m->nedges,
			          p->x, p->y, height, rgb);
		} else {
			uint32_t xy[16];
			for (int i = 0; i < m->nverts; i++)
				xy[i] = project_z(wx[i], wy[i], 0);
			gfx_strips(Z_ENEMIES, xy, m->strips, rgb);
		}
		return;
	}

	int ox = to_sx(p->x), oy = to_sy(p->y);
	uint32_t xy[14];
	for (int i = 0; i < m->nverts; i++) {
		int lx = m->v[i][0], ly = m->v[i][1];
		int sx = ox + ((lx * m00 + ly * m01) >> (FX + PX_SHIFT));
		int sy = oy + ((lx * m10 + ly * m11) >> (FX + PX_SHIFT));
		xy[i] = ((uint32_t) sy << 16) | (sx & 0xffff);
	}
	gfx_strips(Z_ENEMIES, xy, m->strips, rgb);
}

static void draw_pose(const Pose *p, uint32_t rgb) { draw_pose_h(p, rgb, 0); }

/* Solids stand about 1.5 times their model scale tall; mayflies, which are
 * tiny and all spokes, 2.5 times. Spawn ghosts (any
 * other scale) stay as outlines. */
static void draw_model(const Enemy *e, int scale_mul, uint32_t rgb)
{
	Pose p = enemy_pose(e);
	if (scale_mul != ONE) {
		p.sx = fmul(p.sx, scale_mul);
		p.sy = fmul(p.sy, scale_mul);
		draw_pose(&p, rgb);
		return;
	}
	draw_pose_h(&p, rgb, (imax(p.sx, p.sy) * (e->type == EN_MAYFLY ? 5 : 3)) >> (PX_SHIFT + 1));
}

/* Snake tail. p: 0..256 spawn progress (segments grow sideways), 256 when
 * running. */
static void draw_tail(const Enemy *e, int p, uint32_t rgb)
{
	const SnakeTail *t = &tails[e->a0];
	int l, r, top, bottom;   /* world pixels in view */
	view_extent(0, &l, &r, &top, &bottom);
	if ((t->x1 >> PX_SHIFT) < l - 8 || (t->x0 >> PX_SHIFT) > r + 8 ||
	    (t->y1 >> PX_SHIFT) < top - 8 || (t->y0 >> PX_SHIFT) > bottom + 8)
		return;
	/* While shedding load: every other segment, twice as long. */
	int step = shed_load ? 2 : 1;
	for (int i = 0; i < SNAKE_SEGMENTS; i += step) {
		int px, py;
		project(t->sx[i], t->sy[i], &px, &py);
		if (px < -8 || px > SCREEN_W + 8 || py < -8 || py > SCREEN_H + 8)
			continue;
		Pose ps = { &m_segment, t->sx[i], t->sy[i], t->sa[i],
		            (seg_width[i] * p) >> 8, SEG_HEIGHT * step, 0 };
		draw_pose_h(&ps, rgb, 3 + ((seg_width[i] * 5) >> FX));   /* 8 px, down to 3 */
	}
}

static void draw_hole(const Enemy *e, int scale, uint32_t rgb)
{
	int r = fmul(hole_draw_radius(e), scale);
	if (r < F(.3))
		return;
	int segs = clampi((r >> FX) * 4 + 12, 12, 48);
	/* A sphere; spawn rings (any other scale) are outlines only. */
	gfx_sphere(Z_ENEMIES, e->x, e->y, r, 0, rgb, segs, scale == F(1));
}

static void draw_blackhole(const Enemy *e, int spawn_p)
{
	if (spawn_p < 256) {
		/* Rings closing in (entityBlackHole::draw). */
		int k = F(1) - (spawn_p << 4);           /* 1 -> 0 */
		draw_hole(e, F(1) - k, rgb_scale(types[EN_BLACKHOLE].rgb, spawn_p));
		draw_hole(e, (F(1.25) - k) * 4, rgb_scale(types[EN_BLACKHOLE].rgb, imax(0, 192 - spawn_p)));
		return;
	}
	if (e->a0) {
		/* Active: a hot white ring inside a dark red one. */
		draw_hole(e, F(1), RGB(255, 235, 235));
		int r = hole_draw_radius(e) + F(.6);
		gfx_sphere(Z_ENEMIES, e->x, e->y, r, 0, RGB(150, 40, 40), 32, 0);
	} else {
		/* Asleep: a dim pulsing ring. */
		int k = 180 + (fsin(e->a4) >> 6);       /* 116 .. 244 */
		draw_hole(e, F(1), rgb_scale(types[EN_BLACKHOLE].rgb, k));
	}
}

/* The repulsor's three shield lines, sweeping outwards from its face. */
static void draw_shields(const Enemy *e)
{
	int c = fcos(e->angle), s = fsin(e->angle);
	const int v[3] = { e->a3, e->a4, e->a5 };
	for (int i = 0; i < 3; i++) {
		if (v[i] < F(1))
			continue;
		/* (+-8v, 20v) times the PC's .12 scale */
		int lx = fmul(v[i], F(.96)), ly = fmul(v[i], F(2.4));
		int x0 = -lx, y0 = ly, x1 = lx, y1 = ly;
		rotate2d(&x0, &y0, c, s);
		rotate2d(&x1, &y1, c, s);
		gfx_line_world(Z_ENEMIES, e->x + x0, e->y + y0, e->x + x1, e->y + y1,
		               types[EN_REPULSOR].rgb);
	}
}

void enemies_draw(void)
{
	FOR_ACTIVE(i) {
		const Enemy *e = &enemies[i];
		if (e->state == ST_INACTIVE || e->state == ST_DESTROYED)
			continue;
		const TypeInfo *t = &types[e->type];

		if (e->type == EN_SNAKE) {
			/* Its tail can be on screen when its head isn't. */
			if (e->state == ST_INDICATING) {
				if ((e->timer / t->blink_div) & 1) {
					draw_model(e, ONE, t->rgb);
					draw_tail(e, 256, SEG_RGB);
				}
				continue;
			}
			int p = 256, px, py;
			project(e->x, e->y, &px, &py);
			int head = px > -24 && px < SCREEN_W + 24 && py > -24 && py < SCREEN_H + 48;
			if (e->state == ST_SPAWNING) {
				p = 256 - (e->timer * 256) / t->spawn_time;
				int ghost = F(1) + fmul(F(3), F(1) - (p << 4));
				draw_model(e, ghost, rgb_scale(t->rgb, 256 - p));
			}
			if (head)
				draw_model(e, ONE, t->rgb);
			draw_tail(e, p, p < 256 ? rgb_scale(SEG_RGB, p) : SEG_RGB);
			continue;
		}

		/* Skip anything off screen. Black holes and spawn ghosts are big; the
		 * rest reach at most 20 pixels, plus their height upwards. */
		int px, py, m = e->type == EN_BLACKHOLE || e->state == ST_SPAWNING ? 64 : 24;
		if (e->type == EN_REPULSOR)
			m = 80;   /* its shield lines sweep out ahead of it */
		project(e->hx, e->hy, &px, &py);
		if (px < -m || px > SCREEN_W + m || py < -m || py > SCREEN_H + m + 24)
			continue;

		if (e->type == EN_BLACKHOLE) {
			if (e->state == ST_INDICATING) {
				if ((e->timer / t->blink_div) & 1)
					draw_hole(e, F(1), t->rgb);
			} else {
				int p = e->state == ST_SPAWNING ? 256 - (e->timer * 256) / t->spawn_time : 256;
				draw_blackhole(e, p);
			}
			continue;
		}

		if (e->state == ST_INDICATING) {
			if ((e->timer / t->blink_div) & 1)
				draw_model(e, ONE, t->rgb);
			continue;
		}
		if (e->state == ST_SPAWNING && t->spawn_time) {
			int p = 256 - (e->timer * 256) / t->spawn_time;   /* 0 -> 256 */
			if (e->type == EN_TINYSPINNER) {
				/* Fades from white-pink to its normal colour. */
				int g = 255 - (p >> 1);
				draw_model(e, ONE, RGB(255, g, 255));
				continue;
			}
			/* A larger copy closing in, fading as it lands. */
			int ghost = F(1) + fmul(F(3), F(1) - (p << 4));
			draw_model(e, ghost, rgb_scale(t->rgb, 256 - p));
		}
		draw_model(e, ONE, t->rgb);
		if (e->type == EN_REPULSOR && e->state == ST_RUNNING && e->a2)
			draw_shields(e);
	}
	frags_draw();
}

/* Debug: one snake, one black hole and one repulsor, 30 units from the
 * ship. */
void enemies_debug_spawn_specials(void)
{
	static const int type[3] = { EN_SNAKE, EN_BLACKHOLE, EN_REPULSOR };
	int a = rnd() & 4095;
	for (int i = 0; i < 3; i++, a += 1365)
		enemy_spawn(type[i], player.x + 30 * icos(a), player.y + 30 * isin(a), 0);
}

/* Plays the attract mode's demo: shoot whatever is nearest, keep away from
 * everything close by, black holes most of all, and drift back towards the
 * middle. */
void enemies_autopilot(Input *in)
{
	*in = (Input) { .move_full = 1 };
	int ax = (ARENA_WF / 2 - player.x) >> 7, ay = (ARENA_HF / 2 - player.y) >> 7;
	int near = F(60), nx = 0, ny = 0;
	FOR_ACTIVE(i) {
		const Enemy *e = &enemies[i];
		if (e->state != ST_RUNNING && e->state != ST_SPAWNING)
			continue;
		int dx = e->x - player.x, dy = e->y - player.y;
		int d = imax(approx_len(dx, dy), ONE);
		int reach = e->type == EN_BLACKHOLE ? F(26) : F(18);
		if (d < reach) {
			/* Push away along the line between, harder the closer it is. */
			int k = (reach - d) / (d >> 6);
			ax -= ((dx >> 6) * k) >> 5;
			ay -= ((dy >> 6) * k) >> 5;
		}
		if (e->state == ST_RUNNING && d < near) {
			near = d;
			nx = dx + e->vx * 12;   /* lead the shot a little */
			ny = dy + e->vy * 12;
		}
	}
	if (near < F(60))
		vec_unit(nx, ny, &in->fx, &in->fy);
	if (approx_len(ax, ay) > F(.06))
		vec_unit(ax << 4, ay << 4, &in->mx, &in->my);
	if (near < F(6) && num_active > 12)
		in->pressed = PAD_R1;       /* cornered */
}
