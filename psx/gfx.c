/*
 * Display setup, double buffering, primitive allocation and line drawing.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include <inline_c.h>
#include "game.h"

#define PRIM_BYTES (112 * 1024)

typedef struct {
	DISPENV  disp;
	DRAWENV  draw;
	uint32_t ot[OT_LEN];
	uint8_t  prims[PRIM_BYTES];
} RenderBuffer;

static RenderBuffer rb[2];
static int          cur_buf;
static uint8_t     *next_prim;

int cam_x, cam_y;
int gfx_lines;
int gfx_prims_dropped;
int t_cpu, t_gpu;
int frames_dropped;
static int last_vblank;

uint32_t rgb_scale(uint32_t c, int k)
{
	uint32_t r = ((c & 0xff) * k) >> 8;
	uint32_t g = (((c >> 8) & 0xff) * k) >> 8;
	uint32_t b = (((c >> 16) & 0xff) * k) >> 8;
	return RGB(r, g, b);
}

void gfx_init(void)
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
	last_vblank = VSync(-1);
}

void gfx_flip(void)
{
	t_cpu = VSync(1);
	DrawSync(0);
	t_gpu = VSync(1);
	VSync(0);

	/* Shed the grid glow while frames run long; bring it back once there
	 * has been room to spare for a second. */
	static int calm;
	if (t_gpu > LINES_PER_FRAME - 8) {
		shed_load = 1;
		calm = 0;
	} else if (shed_load && t_gpu < LINES_PER_FRAME * 3 / 4 && ++calm >= 60) {
		shed_load = 0;
	}

	int vb = VSync(-1);
	if (vb - last_vblank > 1)
		frames_dropped += vb - last_vblank - 1;
	last_vblank = vb;

	/* Show the previous frame, start drawing the one just built. */
	RenderBuffer *done = &rb[cur_buf];
	PutDispEnv(&rb[cur_buf ^ 1].disp);
	DrawOTagEnv(&done->ot[OT_LEN - 1], &done->draw);

	cur_buf ^= 1;
	next_prim = rb[cur_buf].prims;
	ClearOTagR(rb[cur_buf].ot, OT_LEN);
	gfx_lines = 0;
}

void *gfx_prim(int z, int size)
{
	RenderBuffer *b = &rb[cur_buf];
	if (next_prim + size > &b->prims[PRIM_BYTES]) {
		gfx_prims_dropped++;
		return 0;
	}
	uint8_t *p = next_prim;
	addPrim(&b->ot[z], p);
	next_prim += size;
	return p;
}

#define POLY_G4_SEMI    0x3a000000   /* gouraud quad, semi-transparent */
#define POLY_F3_SEMI    0x22000000   /* flat triangle, semi-transparent */

static inline int offscreen(int x0, int y0, int x1, int y1)
{
	return (x0 < 0 && x1 < 0) || (x0 >= SCREEN_W && x1 >= SCREEN_W) ||
	       (y0 < 0 && y1 < 0) || (y0 >= SCREEN_H && y1 >= SCREEN_H);
}

/* Flat semi-transparent line (GPU command 0x40 + 2), written directly. */
void gfx_line(int z, int x0, int y0, int x1, int y1, uint32_t rgb)
{
	if (offscreen(x0, y0, x1, y1))
		return;
	uint32_t *p = (uint32_t *) gfx_prim(z, 16);
	if (!p)
		return;
	setlen(p, 3);
	p[1] = 0x42000000 | rgb;
	p[2] = ((uint32_t) y0 << 16) | (x0 & 0xffff);
	p[3] = ((uint32_t) y1 << 16) | (x1 & 0xffff);
	gfx_lines++;
}

void gfx_line_world(int z, int x0, int y0, int x1, int y1, uint32_t rgb)
{
	int sx0, sy0, sx1, sy1;
	project(x0, y0, &sx0, &sy0);
	project(x1, y1, &sx1, &sy1);
	gfx_line(z, sx0, sy0, sx1, sy1, rgb);
}

/* ------------------------------------------------------------------------ */
/* 3D view                                                                  */

/* Top-down 3D: the camera looks straight down. Ships, enemies, bullets and
 * particles stay on the play plane, VIEW_DIST from the eye, where the
 * projection is exactly the flat 2D one, so they need no GTE work. The grid
 * is a floor GRID_DEPTH_3D further down: through the GTE it comes out smaller
 * and scrolls slower than the play plane, which gives the parallax.
 *
 * Tilted 3D: the camera leans back 40 degrees from straight down, so the
 * far side of the arena is at the top of the screen and solid shapes show
 * their sides. The look point (the middle of the screen) still projects at
 * scale 1, and everything is projected through the GTE. */
#define VIEW_DIST   320
#define TILT_C      3138          /* cos 40 degrees, 4.12 */
#define TILT_S      2633          /* sin 40 degrees */
#define TILT_H      416           /* screen distance: 1.3x zoom at the look point */

int view_3d, view_tilt;
static int view_cx, view_cy;      /* look point, world pixels */

void view_set_3d(int mode)
{
	view_3d   = mode;
	view_tilt = mode == VIEW_TILT;
	if (!mode)
		return;
	/* Rotation about x: y' = c y + s z, z' = -s y + c z. Points further up
	 * the arena (smaller y) end up further from the eye, and points below the
	 * play plane (larger z) lower on the screen. */
	static MATRIX m = { { { 4096, 0, 0 }, { 0, 4096, 0 }, { 0, 0, 4096 } }, { 0, 0, VIEW_DIST } };
	int c = view_tilt ? TILT_C : 4096, s = view_tilt ? TILT_S : 0;
	m.m[1][1] = c;  m.m[1][2] = s;
	m.m[2][1] = -s; m.m[2][2] = c;
	__asm__ volatile("" ::: "memory");   /* the SDK macros read m behind GCC's back */
	gte_SetRotMatrix(&m);
	gte_SetTransMatrix(&m);
	gte_SetGeomOffset(SCREEN_W / 2, SCREEN_H / 2);
	gte_SetGeomScreen(view_tilt ? TILT_H : VIEW_DIST);
}

void view_begin(void)
{
	view_cx = cam_x + SCREEN_W / 2;
	view_cy = cam_y + SCREEN_H / 2;
}

/* RTPS on (x, y, z), straight from and to CPU registers. (The SDK's
 * gte_ldv0 reads an SVECTOR through memory the compiler doesn't know the
 * asm reads, so it may never store it.) z is depth below the play plane. */
uint32_t view_project_pxz(int px, int py, int z)
{
	uint32_t vxy = ((uint32_t) (py - view_cy) << 16) | ((px - view_cx) & 0xffff);
	uint32_t r;
	__asm__ volatile(
		"mtc2  %1, $0\n\t"
		"mtc2  %2, $1\n\t"
		"nop\n\t"
		"nop\n\t"
		"cop2  0x0180001\n\t"   /* RTPS, sf = 1 */
		"mfc2  %0, $14\n\t"      /* SXY2: waits for the GTE */
		"nop\n\t"
		: "=r" (r) : "r" (vxy), "r" (z));
	return r;
}

/* World pixels seen at depth z: the screen grows by (D + z) / D. Tilted:
 * where the rays through the screen corners meet the plane at depth z. */
void view_extent(int z, int *left, int *right, int *top, int *bottom)
{
	int hw = SCREEN_W / 2, hh = SCREEN_H / 2;
	if (view_tilt) {
		/* Eye at (0, s D, -c D) from the look point. A ray through screen
		 * point (sx, sy) has direction (sx, c sy - s H, s sy + c H). */
		int eye_y = (TILT_S * VIEW_DIST) >> 12, eye_z = -((TILT_C * VIEW_DIST) >> 12);
		int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
		for (int i = 0; i < 4; i++) {
			int sx = (i & 1) ? hw : -hw, sy = (i & 2) ? hh : -hh;
			int dy = (TILT_C * sy - TILT_S * TILT_H) >> 12;
			int dz = (TILT_S * sy + TILT_C * TILT_H) >> 12;
			int t  = z - eye_z;                     /* ray reaches z at t / dz */
			int wx = sx * t / dz, wy = eye_y + dy * t / dz;
			x0 = imin(x0, wx); x1 = imax(x1, wx);
			y0 = imin(y0, wy); y1 = imax(y1, wy);
		}
		*left = view_cx + x0; *right  = view_cx + x1;
		*top  = view_cy + y0; *bottom = view_cy + y1;
		return;
	}
	if (view_3d) {
		hw = hw * (VIEW_DIST + z) / VIEW_DIST;
		hh = hh * (VIEW_DIST + z) / VIEW_DIST;
	}
	int cx = cam_x + SCREEN_W / 2, cy = cam_y + SCREEN_H / 2;
	*left = cx - hw; *right  = cx + hw;
	*top  = cy - hh; *bottom = cy + hh;
}

/* The arena as a box: the grid's edge on the floor, joined to the border
 * on the play plane by four corner posts. */
/* Tilted: walls WALL_HEIGHT tall round the arena, lit like the solids,
 * built from 64-pixel panels so no polygon gets too big for the GPU. */
static void draw_walls(uint32_t rgb)
{
	static const int cx[5] = { 0, ARENA_W * 4, ARENA_W * 4, 0, 0 };
	static const int cy[5] = { 0, 0, ARENA_H * 4, ARENA_H * 4, 0 };
	uint32_t c_top = rgb_scale(rgb, 120), c_base = rgb_scale(rgb, 16);
	int l, r, t, b;
	view_extent(0, &l, &r, &t, &b);
	for (int side = 0; side < 4; side++) {
		int x0 = cx[side], y0 = cy[side], x1 = cx[side + 1], y1 = cy[side + 1];
		int len = iabs(x1 - x0) + iabs(y1 - y0), panels = (len + 63) / 64;
		int dx = (x1 - x0) / panels, dy = (y1 - y0) / panels;
		uint32_t pt = view_project_pxz(x0, y0, -WALL_HEIGHT), pb = view_project_pxz(x0, y0, 0);
		for (int i = 1; i <= panels; i++) {
			int x = i == panels ? x1 : x0 + dx * i, y = i == panels ? y1 : y0 + dy * i;
			uint32_t qt = view_project_pxz(x, y, -WALL_HEIGHT), qb = view_project_pxz(x, y, 0);
			int px = x - dx / 2, py = y - dy / 2;   /* skip panels well out of view */
			if (px >= l - 64 && px <= r + 64 && py >= t - 64 && py <= b + 64) {
				uint32_t *p = (uint32_t *) gfx_prim(Z_BORDER, 36);
				if (p) {
					setlen(p, 8);
					p[1] = POLY_G4_SEMI | c_top; p[2] = pt;
					p[3] = c_top;                p[4] = qt;
					p[5] = c_base;               p[6] = pb;
					p[7] = c_base;               p[8] = qb;
				}
				gfx_line(Z_BORDER, (int16_t) pt, (int16_t) (pt >> 16),
				         (int16_t) qt, (int16_t) (qt >> 16), rgb);
				gfx_line(Z_BORDER, (int16_t) pb, (int16_t) (pb >> 16),
				         (int16_t) qb, (int16_t) (qb >> 16), rgb_scale(rgb, 160));
				gfx_line(Z_BORDER, (int16_t) qt, (int16_t) (qt >> 16),
				         (int16_t) qb, (int16_t) (qb >> 16), rgb_scale(rgb, 110));
			}
			pt = qt;
			pb = qb;
		}
	}
}

void view_draw_well(uint32_t rgb)
{
	if (!view_3d)
		return;
	if (view_tilt) {
		draw_walls(rgb);
		return;
	}
	static const int cx[4] = { 0, ARENA_W * 4, ARENA_W * 4, 0 };
	static const int cy[4] = { 0, 0, ARENA_H * 4, ARENA_H * 4 };
	uint32_t floor[4];
	for (int i = 0; i < 4; i++)
		floor[i] = view_project_pxz(cx[i], cy[i], GRID_DEPTH_3D);
	for (int i = 0; i < 4; i++) {
		int j = (i + 1) & 3;
		gfx_line(Z_BORDER, (int16_t) floor[i], (int16_t) (floor[i] >> 16),
		         (int16_t) floor[j], (int16_t) (floor[j] >> 16), rgb);
		uint32_t top = view_project_pxz(cx[i], cy[i], 0);
		gfx_line(Z_BORDER, (int16_t) top, (int16_t) (top >> 16),
		         (int16_t) floor[i], (int16_t) (floor[i] >> 16), rgb);
	}
}

void gfx_text(int x, int y, const char *text)
{
	RenderBuffer *b = &rb[cur_buf];
	if (next_prim + 2048 >= &b->prims[PRIM_BYTES])
		return;
	next_prim = (uint8_t *) FntSort(&b->ot[Z_HUD], next_prim, x, y, text);
}

/* Flat semi-transparent polylines (GPU command 0x48 + 2) through packed
 * screen points xy[]: strips is count, indices..., count, indices..., 0.
 * The caller culls whole models; the GPU clips the rest. */
void gfx_strips(int z, const uint32_t *xy, const uint8_t *strips, uint32_t rgb)
{
	for (int n; (n = *strips++) != 0; strips += n) {
		uint32_t *p = (uint32_t *) gfx_prim(z, (n + 3) * 4);
		if (!p)
			return;
		setlen(p, n + 2);
		p[1] = 0x4a000000 | rgb;
		for (int i = 0; i < n; i++)
			p[2 + i] = xy[strips[i]];
		p[n + 2] = 0x55555555;
		gfx_lines += n - 1;
	}
}

/* Circle as a flat polyline (GPU command 0x48 + 2). r in world units 20.12. */
void gfx_circle(int z, int x, int y, int r, uint32_t rgb, int segments)
{
	int sx, sy, sr = r >> PX_SHIFT;
	project(x, y, &sx, &sy);
	if (sx + sr < 0 || sx - sr >= SCREEN_W || sy + sr < 0 || sy - sr >= SCREEN_H)
		return;
	if (segments > 120)
		segments = 120;

	if (view_tilt) {
		/* Through the GTE point by point: the circle lies on the plane. */
		uint32_t *p = (uint32_t *) gfx_prim(z, (segments + 4) * 4);
		if (!p)
			return;
		setlen(p, segments + 3);
		p[1] = 0x4a000000 | rgb;
		int step = 4096 / segments, px = x >> PX_SHIFT, py = y >> PX_SHIFT;
		for (int i = 0; i <= segments; i++) {
			int a = (i * step) & 4095;
			p[2 + i] = view_project_pxz(px + ((icos(a) * sr) >> FX),
			                            py + ((isin(a) * sr) >> FX), 0);
		}
		p[segments + 3] = 0x55555555;
		gfx_lines += segments;
		return;
	}

	uint32_t *p = (uint32_t *) gfx_prim(z, (segments + 4) * 4);
	if (!p)
		return;
	setlen(p, segments + 3);
	p[1] = 0x4a000000 | rgb;
	int step = 4096 / segments;
	for (int i = 0; i <= segments; i++) {
		int a = (i * step) & 4095;
		int px = sx + ((icos(a) * sr) >> FX);
		int py = sy + ((isin(a) * sr) >> FX);
		p[2 + i] = ((uint32_t) py << 16) | (px & 0xffff);
	}
	p[segments + 3] = 0x55555555;
	gfx_lines += segments;
}

/* ------------------------------------------------------------------------ */
/* Solid shapes                                                             */

/* A line model raised into a solid, lit like a hologram: every edge becomes
 * a translucent wall, bright along its top and fading to the base; a dim cap
 * fans in from the top edges to the centre; and the edges are drawn over it
 * as lines, the top outline at full colour, the base and the uprights
 * dimmer. Everything is additive, so the faces need no sorting.
 *
 * wx, wy: the model's vertices in world 20.12 on the play plane; strips:
 * the model's edges as polylines (as gfx_strips); edges: the same edges as
 * pairs; (cx, cy): the middle of the cap; height: world pixels, negative
 * for walls without a cap (concave outlines). While the
 * game sheds load, only the edges are drawn. */
#define MAX_SOLID_VERTS 16

static inline uint32_t dim(uint32_t c, int k)   /* k: 0..256 */
{
	return rgb_scale(c, k);
}

void gfx_solid(int z, int n, const int *wx, const int *wy, const uint8_t *strips,
               const uint8_t (*edges)[2], int nedges, int cx, int cy, int height,
               uint32_t rgb)
{
	uint32_t top[MAX_SOLID_VERTS], base[MAX_SOLID_VERTS];
	if (n > MAX_SOLID_VERTS)
		n = MAX_SOLID_VERTS;
	for (int i = 0; i < n; i++)
		base[i] = project_z(wx[i], wy[i], 0);

	int cap = height > 0;   /* a negative height: walls only, no cap */
	if (height < 0)
		height = -height;
	for (int i = 0; i < n; i++)
		top[i] = project_z(wx[i], wy[i], -height);

	if (!shed_load) {
		uint32_t c_top = dim(rgb, 72), c_base = dim(rgb, 8), c_cap = dim(rgb, 32);
		uint32_t mid = project_z(cx, cy, -height);
		for (int k = 0; k < nedges; k++) {
			int a = edges[k][0], b = edges[k][1];
			uint32_t *p = (uint32_t *) gfx_prim(z, 36);
			if (!p)
				return;
			setlen(p, 8);
			p[1] = POLY_G4_SEMI | c_top;  p[2] = top[a];
			p[3] = c_top;                 p[4] = top[b];
			p[5] = c_base;                p[6] = base[a];
			p[7] = c_base;                p[8] = base[b];

			if (!cap)
				continue;
			p = (uint32_t *) gfx_prim(z, 20);
			if (!p)
				return;
			setlen(p, 4);
			p[1] = POLY_F3_SEMI | c_cap;
			p[2] = mid; p[3] = top[a]; p[4] = top[b];
		}
	}

	gfx_strips(z, top, strips, rgb);
	if (shed_load)
		return;
	uint32_t c_low = dim(rgb, 110);
	gfx_strips(z, base, strips, c_low);
	for (int i = 0; i < n; i++)
		gfx_line(z, (int16_t) top[i], (int16_t) (top[i] >> 16),
		         (int16_t) base[i], (int16_t) (base[i] >> 16), c_low);
}

/* A ring raised into a glowing tube wall (black holes): the same lighting as
 * gfx_solid, around a circle of radius r (world 20.12) at (x, y). */
void gfx_cylinder(int z, int x, int y, int r, int height, uint32_t rgb, int segments)
{
	if (!view_3d) {
		gfx_circle(z, x, y, r, rgb, segments);
		return;
	}
	if (segments > 32)
		segments = 32;
	int sr = r >> PX_SHIFT, px = x >> PX_SHIFT, py = y >> PX_SHIFT;
	uint32_t top[33], base[33];
	int step = 4096 / segments;
	for (int i = 0; i <= segments; i++) {
		int a = (i * step) & 4095;
		int cx = px + ((icos(a) * sr) >> FX), cy = py + ((isin(a) * sr) >> FX);
		top[i]  = view_project_pxz(cx, cy, -height);
		base[i] = view_project_pxz(cx, cy, 0);
	}
	if (!shed_load) {
		uint32_t c_top = rgb_scale(rgb, 72), c_base = rgb_scale(rgb, 8);
		for (int i = 0; i < segments; i++) {
			uint32_t *p = (uint32_t *) gfx_prim(z, 36);
			if (!p)
				return;
			setlen(p, 8);
			p[1] = POLY_G4_SEMI | c_top; p[2] = top[i];
			p[3] = c_top;                p[4] = top[i + 1];
			p[5] = c_base;               p[6] = base[i];
			p[7] = c_base;               p[8] = base[i + 1];
		}
	}
	/* The top and base rings as polylines of segments + 1 points. */
	uint8_t strip[36];
	strip[0] = segments + 1;
	for (int i = 0; i <= segments; i++)
		strip[1 + i] = i;
	strip[segments + 2] = 0;
	gfx_strips(z, top, strip, rgb);
	if (!shed_load)
		gfx_strips(z, base, strip, rgb_scale(rgb, 110));
}
