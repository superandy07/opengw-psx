/*
 * Enemies: grunt, wanderer, weaver, spinner, tiny spinner and mayfly
 * (entity*.cpp), the enemy pool and collisions (enemies.cpp, players.cpp,
 * bomb.cpp) and the line fragments enemies break into (entityline.cpp).
 *
 * Differences from the PC version:
 *  - Fixed pool sizes per type (192 enemies in all, PC: 1362).
 *  - Collisions use an 8-unit bucket grid instead of testing every pair.
 *  - Explosions emit 15 particles instead of 60, with shorter lifetimes.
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

#define MODEL(n) { sizeof(n##_v) / sizeof(n##_v[0]), sizeof(n##_e) / sizeof(n##_e[0]), n##_v, n##_e }
static const Model m_grunt = MODEL(grunt), m_wanderer = MODEL(wanderer),
                   m_weaver = MODEL(weaver), m_spinner = MODEL(spinner),
                   m_mayfly = MODEL(mayfly);

/* ------------------------------------------------------------------------ */
/* Types                                                                    */

typedef struct {
	const Model *model;
	int      scale, radius, score;
	uint32_t rgb;
	int      pool_start, pool_count;
	int      spawn_time;
	int      blink_div;   /* indicate-state blink rate */
} TypeInfo;

/* Pool sizes: PC is wanderer 100, grunt 200, spinner 100, tiny 100,
 * weaver 200, mayfly 400. */
#define POOL_WANDERER 16
#define POOL_GRUNT    48
#define POOL_SPINNER  16
#define POOL_TINY     32
#define POOL_WEAVER   32
#define POOL_MAYFLY   48
#define MAX_ENEMIES   (POOL_WANDERER + POOL_GRUNT + POOL_SPINNER + POOL_TINY + POOL_WEAVER + POOL_MAYFLY)

static const TypeInfo types[EN_NUM_TYPES] = {
	[EN_WANDERER]    = { &m_wanderer, F(1.7), F(2.6), 25,  RGB(166, 128, 255), 0,                                       POOL_WANDERER, 40, 5 },
	[EN_GRUNT]       = { &m_grunt,    F(1.5), F(3),   50,  RGB(128, 255, 255), POOL_WANDERER,                           POOL_GRUNT,    40, 5 },
	[EN_SPINNER]     = { &m_spinner,  F(1.6), F(2.5), 100, RGB(255, 128, 255), POOL_WANDERER + POOL_GRUNT,              POOL_SPINNER,  40, 5 },
	[EN_TINYSPINNER] = { &m_spinner,  F(1),   F(2.2), 50,  RGB(255, 128, 255), POOL_WANDERER + POOL_GRUNT + POOL_SPINNER, POOL_TINY,   40, 10 },
	[EN_WEAVER]      = { &m_weaver,   F(1.5), F(2.4), 100, RGB(77, 255, 89),   MAX_ENEMIES - POOL_MAYFLY - POOL_WEAVER, POOL_WEAVER,   40, 5 },
	[EN_MAYFLY]      = { &m_mayfly,   F(0.8), F(2.5), 50,  RGB(128, 128, 255), MAX_ENEMIES - POOL_MAYFLY,               POOL_MAYFLY,   40, 10 },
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
	int a0, a1, a2, a3;         /* per type, see below */
} Enemy;

/* Per-type state:
 *   wanderer: a0 = heading
 *   spinner:  a0, a1 = speed of the missile that killed it
 *   mayfly:   a0 = flip timer, a1 = flip direction, a2, a3 = target */

static Enemy enemies[MAX_ENEMIES];

/* Line fragments from explosions */
#define MAX_FRAGS 160
typedef struct {
	int x, y, hx, hy, vx, vy;
	int c, s;           /* per-frame rotation */
	int alpha;          /* 20.12, starts at 5 and decays */
	int ttl;
	uint32_t rgb;
} Frag;
static Frag frags[MAX_FRAGS];
static int  frag_next;

/* ------------------------------------------------------------------------ */
/* Spatial buckets for collisions                                           */

#define CELL_SHIFT (FX + 3)   /* 8 units */
#define CELLS_X    ((ARENA_W >> 3) + 1)
#define CELLS_Y    ((ARENA_H >> 3) + 1)
static int16_t bucket[CELLS_Y][CELLS_X];
static int16_t bucket_next[MAX_ENEMIES];   /* next enemy in the same cell */

static inline int cell_x(int x) { return clampi(x >> CELL_SHIFT, 0, CELLS_X - 1); }
static inline int cell_y(int y) { return clampi(y >> CELL_SHIFT, 0, CELLS_Y - 1); }

static void buckets_build(void)
{
	int16_t *b = &bucket[0][0];
	for (int i = 0; i < CELLS_X * CELLS_Y; i++)
		b[i] = -1;
	for (int i = 0; i < MAX_ENEMIES; i++) {
		Enemy *e = &enemies[i];
		if (e->state != ST_RUNNING)
			continue;
		int cx = cell_x(e->hx), cy = cell_y(e->hy);
		bucket_next[i] = bucket[cy][cx];
		bucket[cy][cx] = i;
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

void enemies_clear(void)
{
	for (int i = 0; i < MAX_ENEMIES; i++)
		enemies[i].state = ST_INACTIVE;
	for (int i = 0; i < MAX_FRAGS; i++)
		frags[i].ttl = 0;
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
	for (int i = 0; i < MAX_ENEMIES; i++)
		if (enemies[i].state != ST_INACTIVE)
			n++;
	return n;
}

int enemies_wave_alive(int wave)
{
	for (int i = 0; i < MAX_ENEMIES; i++) {
		const Enemy *e = &enemies[i];
		if (e->wave == wave && (e->state == ST_SPAWNING || e->state == ST_RUNNING))
			return 1;
	}
	return 0;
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
	}
	return idx;
}

/* ------------------------------------------------------------------------ */
/* Explosions                                                               */

/* World-space vertex i of e's model, as drawn. */
static void model_vertex(const Enemy *e, int i, int c, int s, int *wx, int *wy)
{
	const Model *m = types[e->type].model;
	int lx = m->v[i][0], ly = m->v[i][1];
	if (e->flipped) { int t = lx; lx = ly; ly = t; }
	lx = fmul(lx, e->sx);
	ly = fmul(ly, e->sy);
	rotate2d(&lx, &ly, c, s);
	*wx = e->hx + lx;
	*wy = e->hy + ly;
}

static void explode(Enemy *e)
{
	const TypeInfo *t = &types[e->type];
	const Model *m = t->model;
	int c = fcos(e->angle), s = fsin(e->angle);

	/* pen * 1.5, clamped */
	uint32_t rgb = t->rgb;
	uint32_t r = imin(255, ((rgb & 0xff) * 3) >> 1);
	uint32_t g = imin(255, (((rgb >> 8) & 0xff) * 3) >> 1);
	uint32_t b = imin(255, (((rgb >> 16) & 0xff) * 3) >> 1);
	rgb = RGB(r, g, b);

	for (int i = 0; i < m->nedges; i++) {
		Frag *f = &frags[frag_next];
		frag_next = (frag_next + 1) % MAX_FRAGS;

		int x0, y0, x1, y1;
		model_vertex(e, m->e[i][0], c, s, &x0, &y0);
		model_vertex(e, m->e[i][1], c, s, &x1, &y1);
		f->x  = (x0 + x1) >> 1;
		f->y  = (y0 + y1) >> 1;
		f->hx = x0 - f->x;
		f->hy = y0 - f->y;

		/* Fly outwards from the centre, +-1 rad, at 0.5 units a frame. */
		int ux, uy;
		if (!vec_unit((f->x - e->hx) << 4, (f->y - e->hy) << 4, &ux, &uy)) {
			int a = rnd() & 4095;
			ux = icos(a);
			uy = isin(a);
		}
		int var = rnd_signed(F(1));
		rotate2d(&ux, &uy, fcos(var), fsin(var));
		f->vx = (ux >> 1) + e->dx / 10;
		f->vy = (uy >> 1) + e->dy / 10;

		int rot = rnd_signed(F(.4));
		f->c = fcos(rot);
		f->s = fsin(rot);
		f->alpha = F(5);
		f->ttl = 100;
		f->rgb = rgb;
	}
}

static void frags_update(void)
{
	for (int i = 0; i < MAX_FRAGS; i++) {
		Frag *f = &frags[i];
		if (f->ttl <= 0)
			continue;
		f->alpha = (f->alpha * 3686) >> FX;   /* 0.9 */
		if (--f->ttl <= 0 || f->alpha < 40) {
			f->ttl = 0;
			continue;
		}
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
	for (int i = 0; i < MAX_FRAGS; i++) {
		const Frag *f = &frags[i];
		if (f->ttl <= 0)
			continue;
		int k = imin(256, f->alpha >> 4);
		gfx_line_world(Z_ENEMIES, f->x + f->hx, f->y + f->hy, f->x - f->hx, f->y - f->hy,
		               rgb_scale(f->rgb, k));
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

static void enemy_hit(Enemy *e, int how, int hvx, int hvy)
{
	if (how == KILL_MISSILE)
		player_add_kill(types[e->type].score);

	explode(e);
	e->state = ST_DESTROYED;
	e->timer = 3;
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
		}
	}
}

void enemies_destroy_all(int except)
{
	for (int i = 0; i < MAX_ENEMIES; i++) {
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
	for (int i = 0; i < MAX_ENEMIES; i++) {
		Enemy *e = &enemies[i];
		if (e->state != ST_SPAWNING && e->state != ST_RUNNING)
			continue;
		int d2 = dist2(e->x - x, e->y - y);
		if (d2 > in2 && d2 < out2)
			enemy_hit(e, KILL_OTHER, 0, 0);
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
	for (int n = 0; n < num_live_bullets; n++) {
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
		e->dx += fmul(away_x, 145) + side * fmul(-away_y, 199);
		e->dy += fmul(away_y, 145) + side * fmul( away_x, 199);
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

/* entity::run: movement, arena bounds, drift decay. */
static void entity_run(Enemy *e)
{
	if (frame_count % 5)
		e->aggr++;                                /* ~ +.0002 a frame */

	e->x += e->vx + e->dx;
	e->y += e->vy + e->dy;

	/* PC uses fmodf, which keeps the sign: mayflies swing around 0. */
	e->angle += e->rot;
	if (e->angle >= TWO_PI)  e->angle -= TWO_PI;
	if (e->angle <= -TWO_PI) e->angle += TWO_PI;

	int hit = arena_clamp(&e->x, &e->y, types[e->type].radius);
	if (hit && e->type == EN_WANDERER) {
		if (hit & 1) e->vx = -e->vx;
		if (hit & 2) e->vy = -e->vy;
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
	}
	entity_run(e);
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
	int px = (dx * k) >> 8, py = (dy * k) >> 8;
	sep_px[i] += px; sep_py[i] += py;
	sep_px[j] -= px; sep_py[j] -= py;
}

static void separate(void)
{
	int any = 0;
	for (int i = 0; i < MAX_ENEMIES; i++) {
		const Enemy *e = &enemies[i];
		if (e->state != ST_RUNNING)
			continue;
		sep_x[i] = e->hx >> 6;
		sep_y[i] = e->hy >> 6;
		sep_r[i] = types[e->type].radius >> 6;
		sep_px[i] = sep_py[i] = 0;
		any = 1;
	}
	if (!any)
		return;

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

	for (int i = 0; i < MAX_ENEMIES; i++) {
		Enemy *e = &enemies[i];
		if (e->state != ST_RUNNING)
			continue;
		e->x += sep_px[i];
		e->y += sep_py[i];
	}
}

void enemies_update(void)
{
	num_live_bullets = 0;
	if (enemies_count(EN_WEAVER))
		for (int i = 0; i < MAX_BULLETS; i++)
			if (bullets[i].alive) {
				vec_unit(bullets[i].vx << 4, bullets[i].vy << 4, &bullet_ux[i], &bullet_uy[i]);
				live_bullets[num_live_bullets++] = i;
			}

	for (int i = 0; i < MAX_ENEMIES; i++) {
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

	buckets_build();
	separate();
	frags_update();
}

/* ------------------------------------------------------------------------ */
/* Drawing                                                                  */

static void draw_model(const Enemy *e, int scale_mul, uint32_t rgb)
{
	const Model *m = types[e->type].model;
	int c = fcos(e->angle), s = fsin(e->angle);
	int ex = e->sx, ey = e->sy;
	if (scale_mul != ONE) {
		ex = fmul(ex, scale_mul);
		ey = fmul(ey, scale_mul);
	}
	/* One scale-then-rotate matrix per enemy instead of per vertex. */
	int m00 = fmul(ex, c), m01 = -fmul(ey, s);
	int m10 = fmul(ex, s), m11 =  fmul(ey, c);
	if (e->flipped) {
		int t = m00; m00 = m01; m01 = t;
		t = m10; m10 = m11; m11 = t;
	}
	int ox = to_sx(e->hx), oy = to_sy(e->hy);
	int sx[9], sy[9];
	for (int i = 0; i < m->nverts; i++) {
		int lx = m->v[i][0], ly = m->v[i][1];
		sx[i] = ox + ((lx * m00 + ly * m01) >> (FX + PX_SHIFT));
		sy[i] = oy + ((lx * m10 + ly * m11) >> (FX + PX_SHIFT));
	}
	for (int i = 0; i < m->nedges; i++) {
		int a = m->e[i][0], b = m->e[i][1];
		gfx_line(Z_ENEMIES, sx[a], sy[a], sx[b], sy[b], rgb);
	}
}

void enemies_draw(void)
{
	for (int i = 0; i < MAX_ENEMIES; i++) {
		const Enemy *e = &enemies[i];
		if (e->state == ST_INACTIVE || e->state == ST_DESTROYED)
			continue;

		/* Skip anything well off screen. */
		int px = to_sx(e->hx), py = to_sy(e->hy);
		if (px < -48 || px > SCREEN_W + 48 || py < -48 || py > SCREEN_H + 48)
			continue;

		const TypeInfo *t = &types[e->type];
		if (e->state == ST_INDICATING) {
			if ((e->timer / t->blink_div) & 1)
				draw_model(e, ONE, t->rgb);
			continue;
		}
		if (e->state == ST_SPAWNING) {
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
	}
	frags_draw();
}
