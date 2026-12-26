/*
 * The warping grid: OpenGW's spring mesh (grid.cpp), reduced to the 34x23
 * points the PC version draws, in fixed point.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include "game.h"

#define GSTEP     4                        /* PC grid draws every 4th line */
#define GW        (ARENA_W / GSTEP + 1)    /* 34 */
#define GH        (ARENA_H / GSTEP + 1)    /* 23 */

/* One pass on this grid moves a ripple 4 units, as the PC's 4 passes do on
 * its 1-unit grid. */
int grid_passes = 1;
int grid_glow   = 1;
int shed_load   = 0;   /* set while frames run long: no glow, fewer particles */

typedef struct {
	int x, y;
	int vx, vy;   /* velocity pre-multiplied by dt (see grid_step) */
} GridPoint;

static GridPoint grid[GH][GW];


/* Projected grid, packed the way the GPU wants it: xy = (y << 16) | x,
 * rgb = 0x00BBGGRR. Filled by grid_project(), read by grid_draw(). */
static uint32_t gxy[GH][GW];
static uint32_t gbase[GH][GW];          /* colour by energy */
static uint32_t grgb[GH][GW];           /* the same plus light pulses */
static uint32_t (*gcol)[GW] = gbase;    /* what grid_draw() sends */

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

static void energy_init(void);

void grid_init(void)
{
	energy_init();
	for (int y = 0; y < GH; y++)
		for (int x = 0; x < GW; x++) {
			GridPoint *p = &grid[y][x];
			p->x  = x * GSTEP * ONE;
			p->y  = y * GSTEP * ONE;
			p->vx = p->vy = 0;
		}
}

/* Grid points that can be on screen, with one cell of slack for warping. */
static int vis_x0, vis_x1, vis_y0, vis_y1;

/* Full step: every inner point, in place, once a pass. */
static void step_full(void)
{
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

/* Checkerboard step: only the points where x + y has this frame's parity,
 * for half the cost. Every point still moves every other frame, but ripples
 * travel about half as fast and fade more slowly. A stiffer spring would
 * make up the speed, but anything past ~1.1 goes unstable in this order.
 * Only the part in view moves; the rest waits until it is seen again. */
static void step_checker(int colour)
{
	int left = imax(1, vis_x0), right = imin(GW - 2, vis_x1);
	int first = imax(1, vis_y0), last = imin(GH - 2, vis_y1);
	for (int y = first; y <= last; y++) {
		int x0 = left + ((left + y + colour) & 1);
		GridPoint *p = &grid[y][x0];
		for (int x = x0; x <= right; x += 2, p += 2) {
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

/* While frames run long the grid drops to the checkerboard step. */
__attribute__((noinline)) static void grid_step(void)
{
	for (int pass = 0; pass < grid_passes; pass++) {
		if (shed_load)
			step_checker((frame_count + pass) & 1);
		else
			step_full();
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

#define MAX_ATTRACTORS 128
static Attractor attractors[MAX_ATTRACTORS];
static int       n_attractors;

static void add_attractor(int x, int y, int r, int w, int s)
{
	if (n_attractors < MAX_ATTRACTORS) {
		Attractor *a = &attractors[n_attractors++];
		a->x = x; a->y = y; a->r = r; a->w = w; a->s = s;
	}
}

/* Disc push without a square root or division per point. The force is
 * d * C * (r^2 - d^2): zero at the centre and the edge, peaking at s when
 * d = r / sqrt(3). C depends only on (s, r), and almost every push in a
 * frame is a bullet with the same (s, r), so it is cached. */
static int disc_constant(int s, int r6)
{
	static int last_s = -1, last_r6 = -1, last_c;
	if (s != last_s || r6 != last_r6) {
		/* C = 2.6 (peak) * 0.3 (dt) * s * 64 / r6^3, in 8.24 */
		/* Three 32-bit divides: libgcc's 64-bit divide uses MIPS32 clz, which
		 * the R3000 doesn't have. */
		unsigned q = 0;
		unsigned as = (unsigned) iabs(s);   /* negative s pulls (black holes) */
		if (r6 > 0) {
			q = (as * 3195u << 4) / (unsigned) r6;
			q = (q << 7) / (unsigned) r6;
			q = (q << 7) / (unsigned) r6;
		}
		last_c  = s < 0 ? -(int) q : (int) q;
		last_s  = s;
		last_r6 = r6;
	}
	return last_c;
}

static void apply_disc(const Attractor *a, int x0, int x1, int y0, int y1)
{
	int r6 = a->r >> 6;
	int r2 = r6 * r6;
	int c  = disc_constant(a->s, r6);

	for (int y = y0; y <= y1; y++) {
		GridPoint *p = &grid[y][x0];
		for (int x = x0; x <= x1; x++, p++) {
			int dx = (p->x - a->x) >> 6;
			int dy = (p->y - a->y) >> 6;
			int w = r2 - (dx * dx + dy * dy);
			if (w <= 0)
				continue;
			int f = (int) (((int64_t) w * c) >> 24);
			p->vx += (dx * f) >> 6;
			p->vy += (dy * f) >> 6;
		}
	}
}

/* Ring push (bomb shockwave, player spawn): needs the distance itself. */
static void apply_ring(const Attractor *a, int x0, int x1, int y0, int y1)
{
	int r6 = a->r >> 6;
	int w6 = a->w >> 6;
	int reach6 = (a->r + a->w) >> 6;
	int reach2 = reach6 * reach6;

	for (int y = y0; y <= y1; y++) {
		GridPoint *p = &grid[y][x0];
		for (int x = x0; x <= x1; x++, p++) {
			int dx = (p->x - a->x) >> 6;
			int dy = (p->y - a->y) >> 6;
			int d2 = dx * dx + dy * dy;
			if (d2 >= reach2 || d2 == 0)
				continue;
			int d = SquareRoot0(d2);
			int off = iabs(d - r6);
			if (d == 0 || off >= w6)
				continue;
			int f = a->s * (w6 - off) / w6;
			f = (f * DT) >> FX;   /* velocities are stored times dt */
			p->vx += f * dx / d;
			p->vy += f * dy / d;
		}
	}
}

__attribute__((noinline)) static void grid_apply_attractors(void)
{
	const int cell = GSTEP * ONE;
	for (int i = 0; i < n_attractors; i++) {
		const Attractor *a = &attractors[i];
		int reach = a->r + a->w;
		int x0 = imax(1,      (a->x - reach) / cell);
		int x1 = imin(GW - 2, (a->x + reach) / cell + 1);
		int y0 = imax(1,      (a->y - reach) / cell);
		int y1 = imin(GH - 2, (a->y + reach) / cell + 1);
		if (shed_load) {   /* nothing outside the view moves */
			x0 = imax(x0, vis_x0); x1 = imin(x1, vis_x1);
			y0 = imax(y0, vis_y0); y1 = imin(y1, vis_y1);
		}
		if (y0 > y1 || x0 > x1)
			continue;
		if (a->w)
			apply_ring(a, x0, x1, y0, y1);
		else
			apply_disc(a, x0, x1, y0, y1);
	}
	n_attractors = 0;
}

#define GRID_CELL_PX (GSTEP << 2)

static void grid_visible(void)
{
	int l, r, top, bottom;
	view_extent(view_3d ? grid_depth() : 0, &l, &r, &top, &bottom);
	vis_x0 = imax(0,      l / GRID_CELL_PX - 1);
	vis_x1 = imin(GW - 1, r / GRID_CELL_PX + 2);
	vis_y0 = imax(0,      top / GRID_CELL_PX - 1);
	vis_y1 = imin(GH - 1, bottom / GRID_CELL_PX + 2);
}

/* Grid colour by "energy" (movement + displacement), 0..180. */
#define ENERGY_MAX 180
static uint32_t energy_rgb[ENERGY_MAX + 1];

static void energy_init(void)
{
	for (int e = 0; e <= ENERGY_MAX; e++) {
		uint32_t r = 6 + (e >> 1), g = 14 + ((e * 3) >> 2), b = 48 + e;
		energy_rgb[e] = (b << 16) | (g << 8) | r;
	}
}

/* Positions are projected every frame. Colours change slowly, so each frame
 * only refreshes the half of them where x + y has the frame's parity. */
static void pulses_apply(void);

void grid_project(void)
{
	static int parity;
	parity ^= 1;
	grid_visible();
	for (int y = vis_y0; y <= vis_y1; y++) {
		const GridPoint *p = &grid[y][vis_x0];
		uint32_t *xy = &gxy[y][vis_x0];
		if (view_3d) {
			int depth = grid_depth() << 3;
			for (int x = vis_x0; x <= vis_x1; x++, p++)
				*xy++ = view_project_8ths(p->x >> (PX_SHIFT - 3), p->y >> (PX_SHIFT - 3), depth);
		} else {
			for (int x = vis_x0; x <= vis_x1; x++, p++) {
				int sx = (p->x >> PX_SHIFT) - cam_x;
				int sy = (p->y >> PX_SHIFT) - cam_y;
				*xy++ = ((uint32_t) sy << 16) | (sx & 0xffff);
			}
		}

		int x0 = vis_x0 + ((vis_x0 + y + parity) & 1);
		p = &grid[y][x0];
		uint32_t *rgb = &gbase[y][x0];
		int rest_x = x0 * GSTEP * ONE;
		int rest_y = y * GSTEP * ONE;
		for (int x = x0; x <= vis_x1; x += 2, p += 2, rgb += 2, rest_x += 2 * GSTEP * ONE) {
			int e = ((iabs(p->vx) + iabs(p->vy)) >> 6)
			      + ((iabs(p->x - rest_x) + iabs(p->y - rest_y)) >> 8);
			*rgb = energy_rgb[imin(e, ENERGY_MAX)];
		}
	}
	pulses_apply();
}

/* ------------------------------------------------------------------------ */
/* Light pulses: as the ship moves, rings of light leave from under it and
 * run out along the grid lines, fading as they spread. Each grid point the
 * ring passes over lights up, and the GPU's gouraud shading carries the
 * light along the lines between points. */
#define MAX_PULSES   2
#define PULSE_EVERY  F(16)      /* a new pulse each 16 units the ship moves */
#define PULSE_SPEED  F(1.1)     /* units a frame */
#define PULSE_RANGE  F(26)
#define PULSE_BAND   F(3.5)     /* half width of the lit ring */

typedef struct { int x, y, r, active; } Pulse;
static Pulse pulses[MAX_PULSES];
static int   pulse_travel, last_px, last_py;

static void pulses_update(void)
{
	int moved = 0;
	if (player.state == ST_RUNNING || game_mode >= GAME_TITLE) {
		moved = approx_len((player.x - last_px) >> 6, (player.y - last_py) >> 6) << 6;
		if (moved > F(3))
			moved = 0;              /* respawned or teleported: no pulse */
	}
	last_px = player.x;
	last_py = player.y;
	pulse_travel += moved;
	if (pulse_travel >= PULSE_EVERY) {
		pulse_travel = 0;
		for (int i = 0; i < MAX_PULSES; i++)
			if (!pulses[i].active) {
				pulses[i] = (Pulse) { player.x, player.y, 0, 1 };
				break;
			}
	}
	for (int i = 0; i < MAX_PULSES; i++)
		if (pulses[i].active && (pulses[i].r += PULSE_SPEED) > PULSE_RANGE)
			pulses[i].active = 0;
}

static inline uint32_t add_light(uint32_t c, int k)   /* k: 0..256 */
{
	int r = (c & 0xff) + ((k * 36) >> 8);
	int g = ((c >> 8) & 0xff) + ((k * 72) >> 8);
	int b = ((c >> 16) & 0xff) + ((k * 88) >> 8);
	return RGB(imin(r, 255), imin(g, 255), imin(b, 255));
}

/* grgb = gbase plus the pulses, over the visible points. */
static void pulses_apply(void)
{
	int any = 0;
	for (int i = 0; i < MAX_PULSES; i++)
		any |= pulses[i].active;
	if (!any) {
		gcol = gbase;
		return;
	}
	gcol = grgb;
	for (int y = vis_y0; y <= vis_y1; y++)
		for (int x = vis_x0; x <= vis_x1; x++)
			grgb[y][x] = gbase[y][x];

	for (int i = 0; i < MAX_PULSES; i++) {
		const Pulse *pl = &pulses[i];
		if (!pl->active)
			continue;
		/* Brightest leaving the ship, gone at the end of its range. */
		int fade = 256 - (pl->r * 256) / PULSE_RANGE;
		int reach = pl->r + PULSE_BAND;
		int gx0 = imax(vis_x0, (pl->x - reach) / (GSTEP * ONE));
		int gx1 = imin(vis_x1, (pl->x + reach) / (GSTEP * ONE) + 1);
		int gy0 = imax(vis_y0, (pl->y - reach) / (GSTEP * ONE));
		int gy1 = imin(vis_y1, (pl->y + reach) / (GSTEP * ONE) + 1);
		for (int y = gy0; y <= gy1; y++)
			for (int x = gx0; x <= gx1; x++) {
				const GridPoint *p = &grid[y][x];
				int d = approx_len((p->x - pl->x) >> 6, (p->y - pl->y) >> 6) << 6;
				int off = iabs(d - pl->r);
				if (off >= PULSE_BAND)
					continue;
				int k = (fade * (PULSE_BAND - off)) / PULSE_BAND;
				grgb[y][x] = add_light(grgb[y][x], k);
			}
	}
}

/* Each grid row and column is sent as one gouraud polyline (GPU command
 * 0x58, +2 for semi-transparent): one colour/xy word pair per point and a
 * terminator, instead of a separate primitive per segment. */
#define POLYLINE_G      0x5a000000   /* gouraud polyline, semi-transparent */
#define POLYLINE_END    0x55555555

static void grid_polyline(const uint32_t *xy, const uint32_t *rgb, int stride,
                          int count, uint32_t xy_offset, int glow)
{
	if (count < 2)
		return;
	uint32_t *pkt = (uint32_t *) gfx_prim(Z_GRID, (count * 2 + 2) * 4);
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
	gfx_lines += count - 1;
}

void grid_draw(void)
{
	/* Only send the part of each row/column that can be on screen, with one
	 * cell of slack either side for warping. */
	/* Same range grid_project filled in. */
	int x0 = vis_x0, x1 = vis_x1, y0 = vis_y0, y1 = vis_y1;

	/* The glow copy is offset by one pixel: down for rows, right for
	 * columns. Points are never far enough off screen for the add to carry
	 * between the packed x and y halves in a way that matters. */
	for (int y = y0; y <= y1; y++) {
		grid_polyline(&gxy[y][x0], &gcol[y][x0], 1, x1 - x0 + 1, 0, 0);
		if (grid_glow && !shed_load)
			grid_polyline(&gxy[y][x0], &gcol[y][x0], 1, x1 - x0 + 1, 0x10000, 1);
	}
	for (int x = x0; x <= x1; x++) {
		grid_polyline(&gxy[y0][x], &gcol[y0][x], GW, y1 - y0 + 1, 0, 0);
		if (grid_glow && !shed_load)
			grid_polyline(&gxy[y0][x], &gcol[y0][x], GW, y1 - y0 + 1, 1, 1);
	}
}

/* ------------------------------------------------------------------------ */

void grid_push(int x, int y, int r, int s) { add_attractor(x, y, r, 0, s); }
void grid_ring(int x, int y, int r, int w, int s) { add_attractor(x, y, r, w, s); }

void grid_update(void)
{
	grid_apply_attractors();
	grid_step();
	pulses_update();
}
