/*
 * The player: ship (entityPlayer1.cpp, player.cpp), missiles
 * (entityplayermissile.cpp), bombs (bomb.cpp), lives and scoring.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include "game.h"

Player player;
Bullet bullets[MAX_BULLETS];
int    bullets_alive;

#define PLAYER_RADIUS   F(2)
#define PLAYER_SCALE    F(1.7)
#define PLAYER_SPEED    F(0.6)        /* half when the stick is under 60% */
#define SPAWN_TIME      40
#define DESTROY_TIME    40
#define SHIELD_TIME     250
#define RESPAWN_WAIT    50
#define BOMB_DELAY      50
#define START_LIVES     5
#define START_BOMBS     5

static const int ship_model[8][2] = {
	{ F(0),    F(-1)   }, { F(1),    F(-.15) }, { F(.5),   F(.7)   },
	{ F(.72),  F(.02)  }, { F(0),    F(-.4)  }, { F(-.72), F(.02)  },
	{ F(-.5),  F(.7)   }, { F(-1),   F(-.15) },
};

/* Bomb shockwave rings (bomb.cpp): grow 2 units a frame up to 100. */
typedef struct { int x, y, r, age, active; } Ring;
#define MAX_RINGS 2
static Ring rings[MAX_RINGS];

int bomb_active(void)
{
	for (int i = 0; i < MAX_RINGS; i++)
		if (rings[i].active)
			return 1;
	return 0;
}

int player_shielded(void)
{
	return player.shield > 0 || player.invincible;
}

static void player_spawn(void)
{
	player.state  = ST_SPAWNING;
	player.timer  = SPAWN_TIME;
	player.shield = SHIELD_TIME;
	player.vx = player.vy = 0;
	player.dx = player.dy = 0;
	sound_play(SFX_SPAWN);
}

void player_new_game(void)
{
	int invincible = player.invincible;
	player = (Player) { 0 };
	player.invincible = invincible;
	player.x  = ARENA_WF / 2;
	player.y  = ARENA_HF / 2;
	player.hx = 0;
	player.hy = -ONE;
	player.lives = START_LIVES;
	player.bombs = START_BOMBS;
	player.multiplier = 1;
	for (int i = 0; i < MAX_BULLETS; i++)
		bullets[i].alive = 0;
	for (int i = 0; i < MAX_RINGS; i++)
		rings[i].active = 0;
	player_spawn();
}

void player_kill(void)
{
	player.state = ST_DESTROYED;
	player.timer = DESTROY_TIME;
	player.multiplier = 1;
	player.kills = 0;
	sound_loop(LOOP_FIRE, -1, ONE);
	sound_loop(LOOP_THRUST, -1, ONE);
	if (player.lives > 1)
		sound_play(SFX_PLAYER_HIT);   /* the last life gets PLAYER_DEAD */
	grid_push(player.x, player.y, F(30), F(3));
	emit(player.x, player.y, 0, 0, 0, F(0.4), F(2.0), 160, 50, RGB(255, 255, 255));
}

/* ------------------------------------------------------------------------ */
/* Point popups (game::showMessageAtLocation): the points a kill earned, at
 * the kill, for 50 frames, shrinking and fading over the last 25. Drawn as
 * line digits so they can scale and fade, which the BIOS-style text can't.
 * Unlike the PC they drift up a little, to read clear of the debris. */

#define MAX_POPUPS  16
#define POPUP_TIME  50

typedef struct { int x, y, value, timer; uint32_t rgb; } Popup;
static Popup popups[MAX_POPUPS];
static int   popup_next;

static void popup_add(int x, int y, int value, uint32_t rgb)
{
	Popup *p = &popups[popup_next];        /* oldest goes first when full */
	popup_next = (popup_next + 1) % MAX_POPUPS;
	/* Halfway to white, so the digits stand out from the debris, which has
	 * the enemy's own colour. */
	uint32_t r = ((rgb & 0xff) + 255) >> 1, g = (((rgb >> 8) & 0xff) + 255) >> 1;
	uint32_t b = (((rgb >> 16) & 0xff) + 255) >> 1;
	p->x = x; p->y = y; p->value = value; p->timer = POPUP_TIME; p->rgb = RGB(r, g, b);
}

static void popups_update(void)
{
	for (int i = 0; i < MAX_POPUPS; i++)
		if (popups[i].timer > 0) {
			popups[i].timer--;
			popups[i].y -= F(.06);   /* drift up, clear of the explosion */
		}
}

/* Seven-segment digits: a top, b top right, c bottom right, d bottom,
 * e bottom left, f top left, g middle. */
static const uint8_t seg_digits[10] = {
	0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f,
};
/* Segment ends on a 0..2 x 0..4 grid (half-units of the cell). */
static const uint8_t seg_ends[7][4] = {
	{ 0, 0, 2, 0 }, { 2, 0, 2, 2 }, { 2, 2, 2, 4 }, { 0, 4, 2, 4 },
	{ 0, 2, 0, 4 }, { 0, 0, 0, 2 }, { 0, 2, 2, 2 },
};

static void popups_draw(void)
{
	for (int i = 0; i < MAX_POPUPS; i++) {
		const Popup *p = &popups[i];
		if (p->timer <= 0)
			continue;
		int k = imin(256, (p->timer * 512) / POPUP_TIME);   /* 1 until halfway, then down to 0 */
		uint32_t rgb = rgb_scale(p->rgb, k);
		int half = (3 * k + 128) >> 8;                       /* cell is 2*half wide, 4*half tall */
		if (half < 1)
			half = 1;

		char digits[8];
		int n = 0;
		for (int v = p->value; n < 8; v /= 10) {
			digits[n++] = v % 10;
			if (v < 10)
				break;
		}
		int sx, sy;
		project(p->x, p->y, &sx, &sy);
		int pitch = 3 * half;
		int x0 = sx + (n * pitch) / 2 - pitch, y0 = sy - 2 * half;   /* rightmost digit */
		for (int d = 0; d < n; d++, x0 -= pitch) {
			int segs = seg_digits[(int) digits[d]];
			for (int g = 0; g < 7; g++)
				if (segs & (1 << g)) {
					const uint8_t *e = seg_ends[g];
					gfx_line(Z_PARTICLES, x0 + e[0] * half, y0 + e[1] * half,
					         x0 + e[2] * half, y0 + e[3] * half, rgb);
				}
		}
	}
}

static void switch_weapons(void);

void player_add_kill(int points, int x, int y, uint32_t rgb)
{
	int earned = points * player.multiplier;
	popup_add(x, y, earned, rgb);
	player.score        += earned;
	player.bomb_counter += earned;
	player.life_counter += earned;
	player.weapon_counter += earned;

	if (player.weapon_counter >= 10000) {
		player.weapon_counter = 0;
		switch_weapons();
	}
	if (player.bomb_counter >= 100000) {
		player.bomb_counter = 0;
		player.bombs++;
		sound_play(SFX_EXTRA_BOMB);
	}
	if (player.life_counter >= 75000) {
		player.life_counter = 0;
		player.lives++;
		sound_play(SFX_EXTRA_LIFE);
	}
	if (++player.kills >= 25) {
		player.kills = 0;
		if (player.multiplier <= 5) {
			player.multiplier++;
			sound_play(SFX_MULTIPLIER);
		}
	}
}

/* ------------------------------------------------------------------------ */

/* The three weapons (player.cpp firePattern1-3). Each missile starts
 * `dist` units out from the ship at an angle off the aim, and flies at an
 * angle off the aim (both as cos/sin, 4.12), plus half the ship's speed. */
typedef struct {
	int16_t dist;           /* 4.12 */
	int16_t pos_c, pos_s;
	int16_t vel_c, vel_s;
} Shot;

#define ROT(c, s) (c), (s)
#define STRAIGHT  ROT(4096, 0)

/* 1: two missiles, 2 units out at +-0.4 rad, flying straight. Every 6 frames. */
static const Shot pattern1[] = {
	{ F(2), ROT(3773,  1595), STRAIGHT },
	{ F(2), ROT(3773, -1595), STRAIGHT },
};
/* 2: fast. A pair at +-0.8 rad that opens out by 0.06 rad, then a single
 * shot straight ahead a frame later; pair, wait 4, single, wait 1... */
static const Shot pattern2_pair[] = {
	{ F(.5), ROT(2854,  2938), ROT(4089,  246) },
	{ F(.5), ROT(2854, -2938), ROT(4089, -246) },
};
static const Shot pattern2_single[] = {
	{ F(.5), STRAIGHT, STRAIGHT },
};
/* 3: five-way spread every 7 frames: one straight, two 0.05 rad out,
 * two 0.09 rad out. */
static const Shot pattern3[] = {
	{ F(2), STRAIGHT,         STRAIGHT },
	{ F(2), ROT(4076,  409),  ROT(4091,  205) },
	{ F(2), ROT(4076, -409),  ROT(4091, -205) },
	{ F(1), ROT(4050,  612),  ROT(4079,  368) },
	{ F(1), ROT(4050, -612),  ROT(4079, -368) },
};

static const struct {
	int speed;              /* 4.12 units a frame */
	int tail;               /* trail length as a multiple of the velocity */
	int push;               /* grid push: PC attractor strength 10, 20, 30 */
} weapons[3] = {
	{ F(.7),  F(2.0),  F(.35) },
	{ F(1.2), F(1.17), F(.7)  },
	{ F(.9),  F(1.56), F(1.05) },
};

/* Fire a whole volley or nothing, as the PC does. */
static void volley(const Shot *shots, int n, int dx, int dy)
{
	Bullet *free[5];
	int found = 0;
	for (int i = 0; i < MAX_BULLETS && found < n; i++)
		if (!bullets[i].alive)
			free[found++] = &bullets[i];
	if (found < n)
		return;

	int speed = weapons[player.weapon].speed;
	for (int k = 0; k < n; k++) {
		const Shot *s = &shots[k];
		Bullet *b = free[k];
		int ox = dx, oy = dy, vx = dx, vy = dy;
		rotate2d(&ox, &oy, s->pos_c, s->pos_s);
		rotate2d(&vx, &vy, s->vel_c, s->vel_s);
		b->alive = 1;
		b->type  = player.weapon;
		b->x  = player.x + fmul(ox, s->dist);
		b->y  = player.y + fmul(oy, s->dist);
		b->vx = fmul(vx, speed) + (player.vx >> 1);
		b->vy = fmul(vy, speed) + (player.vy >> 1);
		b->dx = b->dy = 0;
	}
}

static void fire(int fx, int fy)
{
	if (--player.fire_timer > 0)
		return;

	int dx = fx, dy = fy;
	vec_unit(dx << 6, dy << 6, &dx, &dy);  /* << 6: keep precision in vec_unit */

	switch (player.weapon) {
	case 0:
		player.fire_timer = 6;
		volley(pattern1, 2, dx, dy);
		break;
	case 1:
		player.fire_alt ^= 1;
		if (player.fire_alt) {
			player.fire_timer = 4;
			volley(pattern2_pair, 2, dx, dy);
		} else {
			player.fire_timer = 1;
			volley(pattern2_single, 1, dx, dy);
		}
		break;
	default:
		player.fire_timer = 7;
		volley(pattern3, 5, dx, dy);
		break;
	}
}

/* Every 10,000 points the weapon may change (player::switchWeapons): the
 * first change is always to pattern 2, then a coin toss between 2 and 3. */
static void switch_weapons(void)
{
	player.weapon = player.weapon == 0 ? 1 : 1 + (rnd() & 1);
}

void player_debug_next_weapon(void)
{
	player.weapon = (player.weapon + 1) % 3;
}

static void bullets_update(void)
{
	bullets_alive = 0;
	for (int i = 0; i < MAX_BULLETS; i++) {
		Bullet *b = &bullets[i];
		if (!b->alive)
			continue;
		enemies_steer_bullet(b);
		b->x += b->vx + b->dx;
		b->y += b->vy + b->dy;
		b->dx = (b->dx * 3891) >> FX;   /* drift * .95 */
		b->dy = (b->dy * 3891) >> FX;

		if (b->x < 0 || b->x > ARENA_WF || b->y < 0 || b->y > ARENA_HF) {
			b->alive = 0;
			b->x = clampi(b->x, 0, ARENA_WF);
			b->y = clampi(b->y, 0, ARENA_HF);
			int nx = 0, ny = 0;
			if      (b->x == 0)        nx = ONE;
			else if (b->x == ARENA_WF) nx = -ONE;
			else if (b->y == 0)        ny = ONE;
			else                       ny = -ONE;
			emit(b->x, b->y, nx, ny, ONE, F(0.3), F(0.9), 6, 18, RGB(255, 200, 90));
			sound_play_at(SFX_WALL_HIT, b->x);
			grid_push(b->x, b->y, F(7), F(1.2));
			continue;
		}
		bullets_alive++;
		/* While shedding load: every other step, twice as hard. */
		if (!shed_load)
			grid_push(b->x, b->y, F(4.5), weapons[b->type].push);
		else if ((i ^ frame_count) & 1)
			grid_push(b->x, b->y, F(4.5), weapons[b->type].push * 2);
	}
}

static void rings_update(void)
{
	for (int i = 0; i < MAX_RINGS; i++) {
		Ring *r = &rings[i];
		if (!r->active)
			continue;
		r->r += F(2);
		r->age++;
		if (r->r > F(100)) {
			r->active = 0;
			continue;
		}
		grid_ring(r->x, r->y, r->r, F(6), F(2.5));
		enemies_bomb(r->x, r->y, r->r - F(10), r->r);
	}
}

static void start_bomb(void)
{
	for (int i = 0; i < MAX_RINGS; i++) {
		Ring *r = &rings[i];
		if (r->active)
			continue;
		r->active = 1;
		r->x = player.x;
		r->y = player.y;
		r->r = F(1);
		r->age = 0;
		emit(r->x, r->y, 0, 0, 0, F(1.0), F(1.5), 80, 40, RGB(160, 160, 170));
		return;
	}
}

static void player_run(const Input *in)
{
	/* Bomb */
	if ((in->pressed & (PAD_R1 | PAD_L1)) && !(in->held & PAD_L2) &&
	    player.bombs > 0 && player.bomb_timer <= 0) {
		player.bombs--;
		player.bomb_timer = BOMB_DELAY;
		start_bomb();
		sound_play(SFX_BOMB);
	}
	if (player.bomb_timer > 0)
		player.bomb_timer--;

	/* Movement: turn towards the stick, then thrust along the heading. */
	player.vx = player.vy = 0;
	sound_loop(LOOP_THRUST, (in->mx || in->my) ? SFX_THRUST : -1, ONE);
	if (in->mx || in->my) {
		int tx, ty;
		vec_unit(in->mx << 6, in->my << 6, &tx, &ty);
		player.hx += ((tx - player.hx) * 819) >> FX;   /* 0.2 */
		player.hy += ((ty - player.hy) * 819) >> FX;
		if (iabs(player.hx) + iabs(player.hy) < 64) {
			player.hx = tx;
			player.hy = ty;
		}
		vec_unit(player.hx << 6, player.hy << 6, &player.hx, &player.hy);

		int speed = in->move_full ? PLAYER_SPEED : PLAYER_SPEED / 2;
		player.vx = fmul(player.hx, speed);
		player.vy = fmul(player.hy, speed);
		player.x += player.vx;
		player.y += player.vy;

		int bx = player.x - fmul(player.hx, F(1.2));
		int by = player.y - fmul(player.hy, F(1.2));
		emit(bx, by, -player.hx, -player.hy, F(0.35), F(0.25), F(0.35), 2, 10, RGB(255, 140, 40));
	}
	/* Drift: black holes pull the ship. */
	player.x += player.dx;
	player.y += player.dy;
	player.dx = (player.dx * 3891) >> FX;   /* * .95 */
	player.dy = (player.dy * 3891) >> FX;
	arena_clamp(&player.x, &player.y, PLAYER_RADIUS);

	/* Firing: the PC loops each weapon's shot sound while the stick is held. */
	static const int8_t fire_sfx[3] = { SFX_FIRE, SFX_FIRE2, SFX_FIRE3 };
	sound_loop(LOOP_FIRE, (in->fx || in->fy) ? fire_sfx[player.weapon] : -1, ONE);
	if (in->fx || in->fy)
		fire(in->fx, in->fy);

	/* Shield pushes the grid while it's showing. */
	if (player.shield > 0)
		player.shield--;
	if (player.shield == 60)
		sound_play(SFX_SHIELDS);
	int shield_on = player.shield >= 60 || (player.shield > 0 && ((player.shield / 6) & 1));
	if (shield_on)
		grid_push(player.x, player.y, F(5), F(0.6));
}

void player_update(const Input *in)
{
	popups_update();
	switch (player.state) {
	case ST_SPAWNING: {
		/* Rez-up: a ring pulling the grid in, growing to 29 units. */
		int b = ONE - (player.timer * ONE) / SPAWN_TIME;
		grid_ring(player.x, player.y, fmul(b, F(29)), F(1.5), -F(0.5));
		if (--player.timer <= 0)
			player.state = ST_RUNNING;
		break;
	}
	case ST_RUNNING:
		player_run(in);
		break;
	case ST_DESTROYED:
		if (--player.timer <= 0) {
			player.state = ST_INACTIVE;
			player.respawn_timer = 0;
		}
		break;
	case ST_INACTIVE:
		if (game_mode == GAME_PLAYING && ++player.respawn_timer >= RESPAWN_WAIT) {
			if (--player.lives > 0)
				player_spawn();
			else
				game_over();
		}
		break;
	}

	bullets_update();
	rings_update();
}

/* ------------------------------------------------------------------------ */

static const uint8_t ship_strips[] = { 9, 0, 1, 2, 3, 4, 5, 6, 7, 0, 0 };
static const uint8_t ship_edges[8][2] = { {0, 1}, {1, 2}, {2, 3}, {3, 4},
                                          {4, 5}, {5, 6}, {6, 7}, {7, 0} };

/* In a 3D view the ship is a solid, 8 world pixels tall, without a cap:
 * its outline is concave. */
static void ship_solid(int scale, uint32_t rgb)
{
	int wx[8], wy[8];
	for (int i = 0; i < 8; i++) {
		int mx = fmul(ship_model[i][0], scale);
		int my = fmul(ship_model[i][1], scale);
		wx[i] = player.x + ((my * player.hx - mx * player.hy) >> FX);
		wy[i] = player.y + ((my * player.hy + mx * player.hx) >> FX);
	}
	gfx_solid(Z_SHIP, 8, wx, wy, ship_strips, ship_edges, 8, player.x, player.y, -8, rgb);
}

static void ship_lines(int scale, uint32_t rgb)
{
	int sx[8], sy[8];
	for (int i = 0; i < 8; i++) {
		int mx = fmul(ship_model[i][0], scale);
		int my = fmul(ship_model[i][1], scale);
		/* Model y = -1 is the tail (the PC puts the exhaust there) and the
		 * open claw at +y faces forward: rotate +y onto the heading. */
		int wx = player.x + ((my * player.hx - mx * player.hy) >> FX);
		int wy = player.y + ((my * player.hy + mx * player.hx) >> FX);
		project(wx, wy, &sx[i], &sy[i]);
	}
	for (int i = 0; i < 8; i++) {
		int j = (i + 1) & 7;
		gfx_line(Z_SHIP, sx[i], sy[i], sx[j], sy[j], rgb);
	}
}

void player_draw(void)
{
	popups_draw();
	if (player.state == ST_RUNNING) {
		if (view_3d)
			ship_solid(PLAYER_SCALE, RGB(255, 255, 255));
		else
			ship_lines(PLAYER_SCALE, RGB(255, 255, 255));
		int shield_on = player.shield >= 60 || (player.shield > 0 && ((player.shield / 6) & 1));
		if (shield_on || player.invincible)
			gfx_sphere(Z_SHIP, player.x, player.y, F(3.2), 4, RGB(60, 110, 160), 24, 0);
	} else if (player.state == ST_SPAWNING) {
		/* Fade in, with a larger copy closing in on the ship. */
		int p = 256 - (player.timer * 256) / SPAWN_TIME;
		ship_lines(PLAYER_SCALE, RGB(p, p, p));
		int big = PLAYER_SCALE + fmul(PLAYER_SCALE * 6, F(1) - (p << 4));
		ship_lines(big, RGB(p >> 2, p >> 2, p >> 2));
	}

	for (int i = 0; i < MAX_BULLETS; i++) {
		const Bullet *b = &bullets[i];
		if (!b->alive)
			continue;
		int sx, sy;
		project(b->x, b->y, &sx, &sy);
		gfx_line(Z_BULLETS, sx, sy, sx - span_x(fmul(b->vx, weapons[b->type].tail)),
		         sy - span_y(fmul(b->vy, weapons[b->type].tail)), RGB(255, 230, 140));
	}

	for (int i = 0; i < MAX_RINGS; i++) {
		const Ring *r = &rings[i];
		if (r->active) {
			int k = imax(0, 140 - r->age * 2);
			gfx_circle(Z_BORDER, r->x, r->y, r->r, RGB(k, k, k + 20), 64);
		}
	}
}
