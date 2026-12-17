/*
 * OpenGW PS1 test build
 *
 * A proof of concept for porting OpenGW to the PlayStation. It answers one
 * question before any real porting starts: can the PS1 run the warping grid,
 * the player ship, bullets and particles at 60fps?
 *
 * Differences from the PC version (see grid.cpp, particle.cpp, player.cpp):
 *  - Grid: the PC simulates every point of a 133x89 mesh but only draws every
 *    4th line. Here only the drawn points are simulated (34x23), with the same
 *    spring constants, in 20.12 fixed point and on the main thread.
 *  - Glow: the PC blurs a copy of the frame on the CPU. Here grid lines use the
 *    GPU's additive blending and can be drawn twice (SELECT toggles it).
 *  - Everything is fixed point; there is no FPU on the PS1.
 *
 * Controls (DualShock in analog mode, or digital pad):
 *   Left stick / D-pad          move
 *   Right stick / face buttons  fire (triangle=up, cross=down, square=left,
 *                               circle=right, combine for diagonals)
 *   R1                          bomb (shockwave through the grid)
 *   L1                          cycle grid passes per frame (1-4)
 *   SELECT                      toggle grid glow
 *   START                       toggle performance readout
 *
 * Licence: GPL-3.0, same as OpenGW.
 */

#include <stdint.h>
#include <stdio.h>
#include <psxapi.h>
#include <psxgpu.h>
#include <psxgte.h>
#include <psxpad.h>

/* ------------------------------------------------------------------------ */
/* Fixed point                                                              */

#define FX      12
#ifndef ONE
#define ONE     (1 << FX)   /* psxgte.h also defines this as 4096 */
#endif
#define F(v)    ((int)((v) * ONE))  /* constants only: evaluated at compile time */

static inline int iabs(int v) { return v < 0 ? -v : v; }
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static uint32_t rng_state = 0x1234567;
static inline uint32_t rnd(void)
{
	rng_state = rng_state * 1103515245u + 12345u;
	return rng_state >> 16;
}

/* ------------------------------------------------------------------------ */
/* Display                                                                  */

#define SCREEN_W    320
#define SCREEN_H    240
#define OT_LEN      8
#define PRIM_BYTES  (96 * 1024)

#define Z_HUD       0
#define Z_SHIP      1
#define Z_BULLETS   2
#define Z_PARTICLES 3
#define Z_BORDER    4
#define Z_GRID      (OT_LEN - 1)

typedef struct {
	DISPENV  disp;
	DRAWENV  draw;
	uint32_t ot[OT_LEN];
	uint8_t  prims[PRIM_BYTES];
} RenderBuffer;

static RenderBuffer rb[2];
static int          cur_buf;
static uint8_t     *next_prim;
static int          prims_dropped;

static void *new_prim(int z, int size)
{
	RenderBuffer *b = &rb[cur_buf];
	if (next_prim + size > &b->prims[PRIM_BYTES]) {
		prims_dropped++;
		return 0;
	}
	uint8_t *p = next_prim;
	addPrim(&b->ot[z], p);
	next_prim += size;
	return p;
}

static void setup_display(void)
{
	ResetGraph(0);
	SetVideoMode(MODE_NTSC);

	for (int i = 0; i < 2; i++) {
		SetDefDispEnv(&rb[i].disp, 0, i * SCREEN_H, SCREEN_W, SCREEN_H);
		SetDefDrawEnv(&rb[i].draw, 0, i * SCREEN_H, SCREEN_W, SCREEN_H);
		setRGB0(&rb[i].draw, 0, 0, 0);
		rb[i].draw.isbg  = 1;
		rb[i].draw.dtd   = 1;                    /* dither gouraud lines */
		rb[i].draw.tpage = getTPage(0, 1, 0, 0); /* semi-transparency = additive */
	}

	cur_buf   = 0;
	next_prim = rb[0].prims;
	ClearOTagR(rb[0].ot, OT_LEN);

	FntLoad(960, 0);
	SetDispMask(1);
}

/* Timings in scanlines since the last vblank (NTSC: 263 per frame). */
#define LINES_PER_FRAME 263
static int t_cpu, t_gpu;
static int frames_dropped;
static int last_vblank;

static void flip(void)
{
	t_cpu = VSync(1);
	DrawSync(0);
	t_gpu = VSync(1);
	VSync(0);

	int vb = VSync(-1);
	if (vb - last_vblank > 1)
		frames_dropped += vb - last_vblank - 1;
	last_vblank = vb;

	/* Show the buffer we just finished building, start drawing it. */
	RenderBuffer *done = &rb[cur_buf];
	PutDispEnv(&rb[cur_buf ^ 1].disp);
	DrawOTagEnv(&done->ot[OT_LEN - 1], &done->draw);

	cur_buf ^= 1;
	next_prim = rb[cur_buf].prims;
	ClearOTagR(rb[cur_buf].ot, OT_LEN);
}

/* ------------------------------------------------------------------------ */
/* World                                                                    */

/* Arena size in OpenGW world units (grid.cpp: resolution 133x89 points). */
#define ARENA_W   132
#define ARENA_H   88
#define GSTEP     4                        /* PC grid draws every 4th line */
#define GW        (ARENA_W / GSTEP + 1)    /* 34 */
#define GH        (ARENA_H / GSTEP + 1)    /* 23 */
#define ARENA_WF  (ARENA_W * ONE)
#define ARENA_HF  (ARENA_H * ONE)

/* 4 pixels per world unit: arena is 528x352 px, camera scrolls. */
#define PX_SHIFT  (FX - 2)
#define ARENA_WPX (ARENA_W << 2)
#define ARENA_HPX (ARENA_H << 2)
#define CAM_MARGIN 12

static int cam_x, cam_y;

static inline int to_sx(int x) { return (x >> PX_SHIFT) - cam_x; }
static inline int to_sy(int y) { return (y >> PX_SHIFT) - cam_y; }

/* ------------------------------------------------------------------------ */
/* Grid (spring mesh)                                                       */

typedef struct {
	int x, y;
	int vx, vy;   /* velocity pre-multiplied by dt (see grid_step) */
} GridPoint;

static GridPoint grid[GH][GW];

/* Projected grid, packed the way the GPU wants it: xy = (y << 16) | x,
 * rgb = 0x00BBGGRR. Filled by grid_project(), read by grid_draw(). */
static uint32_t gxy[GH][GW];
static uint32_t grgb[GH][GW];
static int       grid_passes = 2;
static int       grid_glow   = 1;

/* PC constants: q = 12, damping = 1.5, dt = 0.3
 *   vel += (avg - pos) * q * dt   -> * 3.6
 *   vel *= exp(-dt * damping)     -> * 0.6376
 *   pos += vel * dt               -> * 0.3
 *
 * Storing w = vel * dt instead of vel folds the last multiply away:
 *   w   += (avg - pos) * 1.08
 *   w   *= 0.6376
 *   pos += w
 * The R3000's multiply is slow (and GCC expands constant multiplies into long
 * shift/add chains), so both factors are approximated with three shifts:
 *   1.08   ~ 1 + 1/16 + 1/64     = 1.0781
 *   0.6376 ~ 1/2 + 1/8 + 1/64    = 0.6406 */
#define DT         1229    /* 0.3 in 20.12, used to scale attractor pushes */

static inline int spring(int d) { return d + (d >> 4) + (d >> 6); }
static inline int damp(int v)   { return (v >> 1) + (v >> 3) + (v >> 6); }

static void grid_init(void)
{
	for (int y = 0; y < GH; y++)
		for (int x = 0; x < GW; x++) {
			GridPoint *p = &grid[y][x];
			p->x  = x * GSTEP * ONE;
			p->y  = y * GSTEP * ONE;
			p->vx = p->vy = 0;
		}
}

__attribute__((noinline)) static void grid_step(void)
{
	for (int pass = 0; pass < grid_passes; pass++) {
		for (int y = 1; y < GH - 1; y++) {
			GridPoint *p = &grid[y][0];
			for (int x = 1; x < GW - 1; x++) {
				p++;
				const GridPoint *l = p - 1, *r = p + 1;
				const GridPoint *u = p - GW, *d = p + GW;

				int ax = (l->x + r->x + u->x + d->x) >> 2;
				int ay = (l->y + r->y + u->y + d->y) >> 2;

				int vx = damp(p->vx + spring(ax - p->x));
				int vy = damp(p->vy + spring(ay - p->y));
				p->vx = vx;
				p->vy = vy;

				p->x = clampi(p->x + vx, 0, ARENA_WF);
				p->y = clampi(p->y + vy, 0, ARENA_HF);
			}
		}
	}
}

/* Attractors: the PC version (attractor.cpp) collects one-frame pushes from
 * the ship, bullets and bombs, then applies them to every grid point. Here
 * each push only visits the points in its bounding box, and the force is a
 * simple linear falloff from the centre. A ring attractor pushes only points
 * near its radius, which makes the bomb shockwave. */
typedef struct {
	int x, y;   /* centre, 20.12 */
	int r;      /* radius, 20.12 */
	int w;      /* ring half-width, 20.12; 0 = disc */
	int s;      /* strength: velocity added at the peak, 20.12 */
} Attractor;

#define MAX_ATTRACTORS 96
static Attractor attractors[MAX_ATTRACTORS];
static int       n_attractors;

static void add_attractor(int x, int y, int r, int w, int s)
{
	if (n_attractors < MAX_ATTRACTORS) {
		Attractor *a = &attractors[n_attractors++];
		a->x = x; a->y = y; a->r = r; a->w = w; a->s = s;
	}
}

__attribute__((noinline)) static void grid_apply_attractors(void)
{
	for (int i = 0; i < n_attractors; i++) {
		const Attractor *a = &attractors[i];
		int reach = a->r + a->w;
		int cell  = GSTEP * ONE;

		int x0 = imax(1,      (a->x - reach) / cell);
		int x1 = imin(GW - 2, (a->x + reach) / cell + 1);
		int y0 = imax(1,      (a->y - reach) / cell);
		int y1 = imin(GH - 2, (a->y + reach) / cell + 1);

		/* Distances in 26.6 so the squares stay inside 32 bits. */
		int r6 = a->r >> 6;
		int w6 = a->w >> 6;
		int reach6 = reach >> 6;
		int reach2 = reach6 * reach6;

		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				GridPoint *p = &grid[y][x];
				int dx = (p->x - a->x) >> 6;
				int dy = (p->y - a->y) >> 6;
				int d2 = dx * dx + dy * dy;
				if (d2 >= reach2 || d2 == 0)
					continue;

				int d = SquareRoot0(d2);
				if (d == 0)
					continue;

				int f;
				if (w6) {
					int off = iabs(d - r6);
					if (off >= w6)
						continue;
					f = a->s * (w6 - off) / w6;
				} else {
					f = a->s * (r6 - d) / r6;
				}

				f = (f * DT) >> FX;   /* velocities are stored times dt */
				p->vx += f * dx / d;
				p->vy += f * dy / d;
			}
		}
	}
	n_attractors = 0;
}

__attribute__((noinline)) static void grid_project(void)
{
	for (int y = 0; y < GH; y++) {
		const GridPoint *p = &grid[y][0];
		int rest_y = y * GSTEP * ONE;
		for (int x = 0; x < GW; x++, p++) {
			int sx = to_sx(p->x);
			int sy = to_sy(p->y);
			gxy[y][x] = ((uint32_t) sy << 16) | (sx & 0xffff);

			/* Brighten points that are moving or displaced. */
			int e = ((iabs(p->vx) + iabs(p->vy)) >> 6)
			      + ((iabs(p->x - x * GSTEP * ONE) + iabs(p->y - rest_y)) >> 8);
			e = imin(e, 180);
			uint32_t r = 6 + (e >> 1), g = 14 + ((e * 3) >> 2), b = 48 + e;
			grgb[y][x] = (b << 16) | (g << 8) | r;
		}
	}
}

static int lines_drawn;

static inline int offscreen(int x0, int y0, int x1, int y1)
{
	return (x0 < 0 && x1 < 0) || (x0 >= SCREEN_W && x1 >= SCREEN_W) ||
	       (y0 < 0 && y1 < 0) || (y0 >= SCREEN_H && y1 >= SCREEN_H);
}

/* Each grid row and column is sent as one gouraud polyline (GPU command
 * 0x58, +2 for semi-transparent): one colour/xy word pair per point and a
 * terminator, instead of a separate primitive per segment. */
#define POLYLINE_G      0x5a000000   /* gouraud polyline, semi-transparent */
#define POLYLINE_END    0x55555555
#define GRID_CELL_PX    (GSTEP << 2)

static void grid_polyline(const uint32_t *xy, const uint32_t *rgb, int stride,
                          int count, uint32_t xy_offset, int glow)
{
	if (count < 2)
		return;
	uint32_t *pkt = (uint32_t *) new_prim(Z_GRID, (count * 2 + 2) * 4);
	if (!pkt)
		return;
	setlen(pkt, count * 2 + 1);

	uint32_t *w = pkt + 1;
	for (int i = 0; i < count; i++, xy += stride, rgb += stride) {
		uint32_t c = glow ? ((*rgb >> 1) & 0x7f7f7f) : *rgb;
		*w++ = c;
		*w++ = *xy + xy_offset;
	}
	pkt[1] |= POLYLINE_G;
	*w = POLYLINE_END;
	lines_drawn += count - 1;
}

__attribute__((noinline)) static void grid_draw(void)
{
	/* Only send the part of each row/column that can be on screen, with one
	 * cell of slack either side for warping. */
	int x0 = imax(0,      cam_x / GRID_CELL_PX - 1);
	int x1 = imin(GW - 1, (cam_x + SCREEN_W) / GRID_CELL_PX + 2);
	int y0 = imax(0,      cam_y / GRID_CELL_PX - 1);
	int y1 = imin(GH - 1, (cam_y + SCREEN_H) / GRID_CELL_PX + 2);

	/* The glow copy is offset by one pixel: down for rows, right for
	 * columns. Points are never far enough off screen for the add to carry
	 * between the packed x and y halves in a way that matters. */
	for (int y = y0; y <= y1; y++) {
		grid_polyline(&gxy[y][x0], &grgb[y][x0], 1, x1 - x0 + 1, 0, 0);
		if (grid_glow)
			grid_polyline(&gxy[y][x0], &grgb[y][x0], 1, x1 - x0 + 1, 0x10000, 1);
	}
	for (int x = x0; x <= x1; x++) {
		grid_polyline(&gxy[y0][x], &grgb[y0][x], GW, y1 - y0 + 1, 0, 0);
		if (grid_glow)
			grid_polyline(&gxy[y0][x], &grgb[y0][x], GW, y1 - y0 + 1, 1, 1);
	}
}

/* ------------------------------------------------------------------------ */
/* Simple line drawing for entities                                         */

static void line_f2(int z, int x0, int y0, int x1, int y1, int r, int g, int b)
{
	if (offscreen(x0, y0, x1, y1))
		return;
	LINE_F2 *l = (LINE_F2 *) new_prim(z, sizeof(LINE_F2));
	if (!l)
		return;
	setLineF2(l);
	setSemiTrans(l, 1);
	setRGB0(l, r, g, b);
	setXY2(l, x0, y0, x1, y1);
	lines_drawn++;
}

/* ------------------------------------------------------------------------ */
/* Particles (particle.cpp: 3000 on PC)                                     */

#define MAX_PARTICLES 384

typedef struct {
	int     x, y, vx, vy;
	int16_t life, max_life;
	uint8_t r, g, b;
} Particle;

static Particle particles[MAX_PARTICLES];
static int      particle_next;
static int      particles_alive;

#define PARTICLE_DRAG 3768   /* 0.92, as in the PC exhaust emitter */

/* (dx, dy) is a unit direction in 20.12; (0, 0) emits in all directions.
 * spread is the sideways jitter, in 20.12 (ONE = up to 45 degrees). */
static void emit(int x, int y, int dx, int dy, int spread, int speed_min, int speed_rnd,
                 int count, int life, int r, int g, int b)
{
	for (int i = 0; i < count; i++) {
		Particle *p = &particles[particle_next];
		particle_next = (particle_next + 1) % MAX_PARTICLES;

		int ux, uy;
		if (dx == 0 && dy == 0) {
			int a = rnd() & 4095;
			ux = icos(a);
			uy = isin(a);
		} else {
			int j = spread ? (int)(rnd() % (spread * 2)) - spread : 0;
			ux = dx + ((-dy * j) >> FX);
			uy = dy + (( dx * j) >> FX);
		}
		int s = speed_min + (speed_rnd ? (int)(rnd() % speed_rnd) : 0);
		p->x  = x;
		p->y  = y;
		p->vx = (ux * s) >> FX;
		p->vy = (uy * s) >> FX;
		p->life = p->max_life = life + (rnd() % (life / 2 + 1));
		p->r = r; p->g = g; p->b = b;
	}
}

__attribute__((noinline)) static void particles_update(void)
{
	particles_alive = 0;
	for (int i = 0; i < MAX_PARTICLES; i++) {
		Particle *p = &particles[i];
		if (p->life <= 0)
			continue;
		p->life--;
		particles_alive++;

		p->vx = (p->vx * PARTICLE_DRAG) >> FX;
		p->vy = (p->vy * PARTICLE_DRAG) >> FX;
		p->x += p->vx;
		p->y += p->vy;

		if (p->x < 0)        { p->x = 0;        p->vx = -p->vx; }
		if (p->x > ARENA_WF) { p->x = ARENA_WF; p->vx = -p->vx; }
		if (p->y < 0)        { p->y = 0;        p->vy = -p->vy; }
		if (p->y > ARENA_HF) { p->y = ARENA_HF; p->vy = -p->vy; }
	}
}

__attribute__((noinline)) static void particles_draw(void)
{
	for (int i = 0; i < MAX_PARTICLES; i++) {
		const Particle *p = &particles[i];
		if (p->life <= 0)
			continue;
		int k  = (p->life << 8) / p->max_life;
		int x0 = to_sx(p->x), y0 = to_sy(p->y);
		int x1 = to_sx(p->x - p->vx * 3), y1 = to_sy(p->y - p->vy * 3);
		if (x0 == x1 && y0 == y1)
			x1++;
		line_f2(Z_PARTICLES, x0, y0, x1, y1,
		        (p->r * k) >> 8, (p->g * k) >> 8, (p->b * k) >> 8);
	}
}

/* ------------------------------------------------------------------------ */
/* Bullets                                                                  */

#define MAX_BULLETS   64
#define BULLET_SPEED  F(1.6)
#define FIRE_DELAY    5

typedef struct {
	int x, y, vx, vy;
	int alive;
} Bullet;

static Bullet bullets[MAX_BULLETS];

static void fire(int x, int y, int dx, int dy)
{
	/* Two parallel streams, as in the PC version's default weapon. */
	int px = -dy, py = dx;  /* perpendicular, unit length in 20.12 */
	for (int side = -1; side <= 1; side += 2) {
		for (int i = 0; i < MAX_BULLETS; i++) {
			Bullet *b = &bullets[i];
			if (b->alive)
				continue;
			b->alive = 1;
			b->x  = x + ((px * side * 3) >> 3) + dx;
			b->y  = y + ((py * side * 3) >> 3) + dy;
			b->vx = (dx * BULLET_SPEED) >> FX;
			b->vy = (dy * BULLET_SPEED) >> FX;
			break;
		}
	}
}

static int bullets_alive;

__attribute__((noinline)) static void bullets_update(void)
{
	bullets_alive = 0;
	for (int i = 0; i < MAX_BULLETS; i++) {
		Bullet *b = &bullets[i];
		if (!b->alive)
			continue;
		b->x += b->vx;
		b->y += b->vy;

		if (b->x < 0 || b->x > ARENA_WF || b->y < 0 || b->y > ARENA_HF) {
			b->alive = 0;
			b->x = clampi(b->x, 0, ARENA_WF);
			b->y = clampi(b->y, 0, ARENA_HF);
			/* Sparks back off the wall, and a dent in the grid. */
			int nx = 0, ny = 0;
			if      (b->x == 0)        nx = ONE;
			else if (b->x == ARENA_WF) nx = -ONE;
			else if (b->y == 0)        ny = ONE;
			else                       ny = -ONE;
			emit(b->x, b->y, nx, ny, ONE, F(0.3), F(0.9), 8, 18, 255, 200, 90);
			add_attractor(b->x, b->y, F(7), 0, F(1.2));
			continue;
		}
		bullets_alive++;
		add_attractor(b->x, b->y, F(4.5), 0, F(0.35));
	}
}

__attribute__((noinline)) static void bullets_draw(void)
{
	for (int i = 0; i < MAX_BULLETS; i++) {
		const Bullet *b = &bullets[i];
		if (!b->alive)
			continue;
		int x0 = to_sx(b->x), y0 = to_sy(b->y);
		int x1 = to_sx(b->x - b->vx), y1 = to_sy(b->y - b->vy);
		line_f2(Z_BULLETS, x0, y0, x1, y1, 255, 230, 140);
	}
}

/* ------------------------------------------------------------------------ */
/* Player ship (entityPlayer1.cpp model)                                     */

static const int ship_model[8][2] = {
	{ F(0),    F(-1)   },
	{ F(1),    F(-.15) },
	{ F(.5),   F(.7)   },
	{ F(.72),  F(.02)  },
	{ F(0),    F(-.4)  },
	{ F(-.72), F(.02)  },
	{ F(-.5),  F(.7)   },
	{ F(-1),   F(-.15) },
};

#define SHIP_SCALE  F(1.6)
#define SHIP_SPEED  F(0.55)

static int ship_x, ship_y;
static int ship_hx = 0, ship_hy = -ONE;  /* heading, unit vector */
static int fire_timer;

static int bomb_t = -1;
static int bomb_x, bomb_y;

static void normalize(int *x, int *y)
{
	int len = SquareRoot12(((*x) * (*x) + (*y) * (*y)) >> FX);
	if (len > 0) {
		*x = (*x << FX) / len;
		*y = (*y << FX) / len;
	}
}

__attribute__((noinline)) static void ship_draw(void)
{
	/* Model y = -1 is the nose; rotate so it points along the heading. */
	int sx[8], sy[8];
	for (int i = 0; i < 8; i++) {
		int mx = (ship_model[i][0] * SHIP_SCALE) >> FX;
		int my = (ship_model[i][1] * SHIP_SCALE) >> FX;
		int wx = ship_x + ((-my * ship_hx + mx * -ship_hy) >> FX);
		int wy = ship_y + ((-my * ship_hy + mx *  ship_hx) >> FX);
		sx[i] = to_sx(wx);
		sy[i] = to_sy(wy);
	}
	for (int i = 0; i < 8; i++) {
		int j = (i + 1) & 7;
		line_f2(Z_SHIP, sx[i], sy[i], sx[j], sy[j], 255, 255, 255);
		line_f2(Z_SHIP, sx[i] + 1, sy[i], sx[j] + 1, sy[j], 90, 90, 110);
	}
}

/* ------------------------------------------------------------------------ */
/* Input                                                                    */

static uint8_t pad_buf[2][34];
static uint16_t pad_prev;

typedef struct {
	int mx, my;      /* move, 20.12, length <= 1 */
	int fx, fy;      /* fire direction, 20.12, length <= 1 */
	uint16_t pressed; /* buttons that went down this frame */
	uint16_t held;
} Input;

#define STICK_DEAD 28

static void stick(int raw_x, int raw_y, int *ox, int *oy)
{
	int x = raw_x - 128, y = raw_y - 128;
	if (x * x + y * y < STICK_DEAD * STICK_DEAD) {
		*ox = *oy = 0;
		return;
	}
	x = (x * ONE) / 127;
	y = (y * ONE) / 127;
	int len2 = (x * x + y * y) >> FX;
	if (len2 > ONE)
		normalize(&x, &y);
	*ox = x;
	*oy = y;
}

static void dir_from_buttons(uint16_t held, uint16_t up, uint16_t down,
                             uint16_t left, uint16_t right, int *ox, int *oy)
{
	int x = ((held & right) ? ONE : 0) - ((held & left) ? ONE : 0);
	int y = ((held & down) ? ONE : 0) - ((held & up) ? ONE : 0);
	if (x && y) {
		x = (x * 2896) >> FX;  /* 1/sqrt(2) */
		y = (y * 2896) >> FX;
	}
	*ox = x;
	*oy = y;
}

static void read_input(Input *in)
{
	PADTYPE *pad = (PADTYPE *) pad_buf[0];
	in->mx = in->my = in->fx = in->fy = 0;
	in->held = in->pressed = 0;

	if (pad->stat != 0)
		return;
	if (pad->type != PAD_ID_DIGITAL && pad->type != PAD_ID_ANALOG_STICK &&
	    pad->type != PAD_ID_ANALOG)
		return;

	uint16_t held = ~pad->btn;
	in->held    = held;
	in->pressed = held & ~pad_prev;
	pad_prev    = held;

	dir_from_buttons(held, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, &in->mx, &in->my);
	dir_from_buttons(held, PAD_TRIANGLE, PAD_CROSS, PAD_SQUARE, PAD_CIRCLE, &in->fx, &in->fy);

	if (pad->type == PAD_ID_ANALOG_STICK || pad->type == PAD_ID_ANALOG) {
		int x, y;
		stick(pad->ls_x, pad->ls_y, &x, &y);
		if (x || y) { in->mx = x; in->my = y; }
		stick(pad->rs_x, pad->rs_y, &x, &y);
		if (x || y) { in->fx = x; in->fy = y; }
	}
}

/* ------------------------------------------------------------------------ */
/* Game update                                                              */

__attribute__((noinline)) static void update(const Input *in)
{
	/* Movement */
	ship_x = clampi(ship_x + ((in->mx * SHIP_SPEED) >> FX), F(1), ARENA_WF - F(1));
	ship_y = clampi(ship_y + ((in->my * SHIP_SPEED) >> FX), F(1), ARENA_HF - F(1));

	if (in->mx || in->my) {
		/* Turn smoothly towards the direction of travel. */
		int tx = in->mx, ty = in->my;
		normalize(&tx, &ty);
		ship_hx += (tx - ship_hx) >> 2;
		ship_hy += (ty - ship_hy) >> 2;
		if (ship_hx == 0 && ship_hy == 0)
			ship_hx = tx, ship_hy = ty;
		normalize(&ship_hx, &ship_hy);

		/* Exhaust out of the back of the ship. */
		int back_x = ship_x - ((ship_hx * F(1.2)) >> FX);
		int back_y = ship_y - ((ship_hy * F(1.2)) >> FX);
		emit(back_x, back_y, -ship_hx, -ship_hy, F(0.35), F(0.25), F(0.35), 2, 10, 255, 140, 40);
	}
	add_attractor(ship_x, ship_y, F(5), 0, F(0.6));

	/* Firing */
	if (fire_timer > 0)
		fire_timer--;
	if ((in->fx || in->fy) && fire_timer == 0) {
		int dx = in->fx, dy = in->fy;
		normalize(&dx, &dy);
		fire(ship_x, ship_y, dx, dy);
		fire_timer = FIRE_DELAY;
	}

	/* Bomb: an expanding ring through the grid, plus a particle burst. */
	if ((in->pressed & PAD_R1) && bomb_t < 0) {
		bomb_t = 0;
		bomb_x = ship_x;
		bomb_y = ship_y;
		emit(bomb_x, bomb_y, 0, 0, 0, F(0.6), F(2.2), 220, 40, 200, 220, 255);
	}
	if (bomb_t >= 0) {
		add_attractor(bomb_x, bomb_y, F(2) + bomb_t * F(3), F(5), F(2.5));
		if (++bomb_t > 50)
			bomb_t = -1;
	}

	if (in->pressed & PAD_L1)
		grid_passes = (grid_passes % 4) + 1;

	bullets_update();
	particles_update();

	/* Camera follows the ship, clamped to the arena. */
	cam_x = clampi((ship_x >> PX_SHIFT) - SCREEN_W / 2, -CAM_MARGIN, ARENA_WPX + CAM_MARGIN - SCREEN_W);
	cam_y = clampi((ship_y >> PX_SHIFT) - SCREEN_H / 2, -CAM_MARGIN, ARENA_HPX + CAM_MARGIN - SCREEN_H);
}

static void border_draw(void)
{
	int x0 = to_sx(0), y0 = to_sy(0);
	int x1 = to_sx(ARENA_WF), y1 = to_sy(ARENA_HF);
	line_f2(Z_BORDER, x0, y0, x1, y0, 200, 200, 255);
	line_f2(Z_BORDER, x1, y0, x1, y1, 200, 200, 255);
	line_f2(Z_BORDER, x1, y1, x0, y1, 200, 200, 255);
	line_f2(Z_BORDER, x0, y1, x0, y0, 200, 200, 255);
}

/* ------------------------------------------------------------------------ */
/* HUD                                                                      */

static int show_hud = 1;
/* Scanline running averages (24.8) for the whole CPU frame, the whole frame
 * including waiting for the GPU, and each stage of the CPU frame. */
static int avg_cpu, avg_gpu;
enum { ST_START, ST_UPDATE, ST_GRID, ST_DRAW, ST_COUNT };
static const char *const stage_names[ST_COUNT] = { "START", "UPD", "GRID", "DRAW" };
static int stage_t[ST_COUNT];
static int avg_stage[ST_COUNT];

static int pct(int avg) { return ((avg >> 8) * 100) / LINES_PER_FRAME; }

static void hud_draw(void)
{
	for (int i = 0; i < ST_COUNT; i++)
		avg_stage[i] += ((stage_t[i] << 8) - avg_stage[i]) >> 4;
	avg_cpu  += ((t_cpu << 8) - avg_cpu) >> 4;
	avg_gpu  += ((t_gpu << 8) - avg_gpu) >> 4;

	if (!show_hud)
		return;

	/* Formatting costs more than drawing, so refresh the text every 8 frames. */
	static char text[256];
	static int  refresh;
	if ((refresh++ & 7) == 0) {
		snprintf(text, sizeof(text),
		         "OPENGW PSX TEST\n"
		         "CPU %3d%%  FRAME %3d%%\n"
		         "%s %d %s %d %s %d %s %d\n"
		         "LINES %4d  PARTICLES %3d  BULLETS %2d\n"
		         "PASSES %d (L1)  GLOW %s (SEL)\n"
		         "DROPPED FRAMES %d%s",
		         pct(avg_cpu), pct(avg_gpu),
		         stage_names[0], pct(avg_stage[0]), stage_names[1], pct(avg_stage[1]),
		         stage_names[2], pct(avg_stage[2]), stage_names[3], pct(avg_stage[3]),
		         lines_drawn, particles_alive, bullets_alive,
		         grid_passes, grid_glow ? "ON " : "OFF",
		         frames_dropped, prims_dropped ? "  PRIMBUF FULL" : "");
	}

	RenderBuffer *b = &rb[cur_buf];
	uint8_t *end = &b->prims[PRIM_BYTES];
	if (next_prim + 1024 < end)
		next_prim = (uint8_t *) FntSort(&b->ot[Z_HUD], next_prim, 8, 8, text);
}

/* ------------------------------------------------------------------------ */

int main(int argc, const char **argv)
{
	(void) argc;
	(void) argv;

	setup_display();
	InitGeom();

	InitPAD(pad_buf[0], 34, pad_buf[1], 34);
	StartPAD();
	ChangeClearPAD(0);

	grid_init();
	ship_x = ARENA_WF / 2;
	ship_y = ARENA_HF / 2;

	last_vblank = VSync(-1);

	for (;;) {
		Input in;
		read_input(&in);
		if (in.pressed & PAD_SELECT) grid_glow ^= 1;
		if (in.pressed & PAD_START)  show_hud ^= 1;

		/* Stage timers, in scanlines. START is the time between the vblank
		 * and the start of this frame's work (submitting the previous frame,
		 * reading the pad). */
		int t0 = VSync(1);
		lines_drawn = 0;
		update(&in);
		int t1 = VSync(1);
		grid_apply_attractors();
		grid_step();
		int t2 = VSync(1);

		grid_project();
		grid_draw();
		border_draw();
		particles_draw();
		bullets_draw();
		ship_draw();
		int t3 = VSync(1);
		stage_t[ST_START]  = t0;
		stage_t[ST_UPDATE] = t1 - t0;
		stage_t[ST_GRID]   = t2 - t1;
		stage_t[ST_DRAW]   = t3 - t2;
		hud_draw();

		flip();
	}

	return 0;
}
