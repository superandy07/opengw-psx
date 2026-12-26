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

int game_ticks = 1;
int update_lines;   /* the last frame's game steps, all of them, in scanlines */

/* Two ways to cope when frames run long:
 *
 * 1. Shed load: no grid glow, simpler solids, fewer particles. Judged by
 *    what a frame with one game step in it would take; back to normal once
 *    there has been room to spare for a second.
 * 2. If frames still don't fit in one refresh, draw every second one (or
 *    third, at worst) and run that many game steps for each drawn frame.
 *    The game keeps its speed at 30 frames a second; before, everything
 *    went into slow motion. */
#define MAX_TICKS 3

static void adapt_to_load(void)
{
	static int calm, over, under;
	int step = update_lines / game_ticks, fixed = t_gpu - update_lines;
	int one = fixed + step;
	if (one > LINES_PER_FRAME - 8) {
		shed_load = 1;
		calm = 0;
	} else if (shed_load && one < LINES_PER_FRAME * 3 / 4 && ++calm >= 60) {
		shed_load = 0;
	}

	/* Too slow twice running: a step more per frame. Comfortable with one
	 * fewer for a third of a second: back down. */
	int fewer = game_ticks - 1;
	over  = t_gpu > LINES_PER_FRAME * game_ticks - 4 ? over + 1 : 0;
	under = fewer && fixed + step * fewer < LINES_PER_FRAME * fewer * 9 / 10
	      ? under + game_ticks : 0;
	if (over >= 2 && game_ticks < MAX_TICKS) {
		game_ticks++;
		over = under = 0;
	} else if (under >= 20) {
		game_ticks--;
		over = under = 0;
	}
}

void gfx_flip(void)
{
	int ticks = game_ticks;
	t_cpu = VSync(1);
	DrawSync(0);
	t_gpu = VSync(1);
	do
		VSync(0);
	while (VSync(-1) - last_vblank < ticks);

	int vb = VSync(-1);
	if (vb - last_vblank > ticks)
		frames_dropped += vb - last_vblank - ticks;
	last_vblank = vb;
	adapt_to_load();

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
	/* addPrim and setlen in one: a table entry is only ever an address. */
	*(uint32_t *) p = ((uint32_t) (size / 4 - 1) << 24) | (b->ot[z] & 0xffffff);
	b->ot[z] = (uint32_t) p & 0xffffff;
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
 * their sides. The look point (the middle of the screen) projects at 1.3
 * times the flat view's scale, all of it through the GTE. */
#define VIEW_DIST   320
#define TILT_C      3138          /* cos 40 degrees, 4.12 */
#define TILT_S      2633          /* sin 40 degrees */
#define TILT_H      416           /* screen distance: 1.3x zoom at the look point */

int view_3d, view_tilt;
static int view_cx, view_cy;      /* look point, world pixels */
int view_cx8, view_cy8;

void view_set_3d(int mode)
{
	view_3d   = mode;
	view_tilt = mode == VIEW_TILT;
	if (!mode)
		return;
	/* Rotation about x: y' = c y + s z, z' = -s y + c z. Points further up
	 * the arena (smaller y) end up further from the eye, and points below the
	 * play plane (larger z) lower on the screen. */
	static MATRIX m = { { { 4096, 0, 0 }, { 0, 4096, 0 }, { 0, 0, 4096 } }, { 0, 0, VIEW_DIST << 3 } };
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
	view_cx8 = view_cx << 3;
	view_cy8 = view_cy << 3;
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

/* The edge of the arena, as a flat line on the play plane. Tilted, it goes
 * in 64-pixel pieces, skipping those well out of view: a far corner can be
 * behind the eye, or too far away for one GPU line. */
void view_draw_border(uint32_t rgb)
{
	if (!view_tilt) {
		gfx_line_world(Z_BORDER, 0, 0, ARENA_WF, 0, rgb);
		gfx_line_world(Z_BORDER, ARENA_WF, 0, ARENA_WF, ARENA_HF, rgb);
		gfx_line_world(Z_BORDER, ARENA_WF, ARENA_HF, 0, ARENA_HF, rgb);
		gfx_line_world(Z_BORDER, 0, ARENA_HF, 0, 0, rgb);
		return;
	}
	static const int cx[5] = { 0, ARENA_W * 4, ARENA_W * 4, 0, 0 };
	static const int cy[5] = { 0, 0, ARENA_H * 4, ARENA_H * 4, 0 };
	int l, r, t, b;
	view_extent(0, &l, &r, &t, &b);
	for (int side = 0; side < 4; side++) {
		int x0 = cx[side], y0 = cy[side], x1 = cx[side + 1], y1 = cy[side + 1];
		int len = iabs(x1 - x0) + iabs(y1 - y0), pieces = (len + 63) / 64;
		for (int i = 0; i < pieces; i++) {
			int ax = x0 + (x1 - x0) * i / pieces, ay = y0 + (y1 - y0) * i / pieces;
			int bx = x0 + (x1 - x0) * (i + 1) / pieces, by = y0 + (y1 - y0) * (i + 1) / pieces;
			int mx = (ax + bx) / 2, my = (ay + by) / 2;
			if (mx < l - 64 || mx > r + 64 || my < t - 64 || my > b + 64)
				continue;
			uint32_t p = view_project_pxz(ax, ay, 0), q = view_project_pxz(bx, by, 0);
			gfx_line(Z_BORDER, (int16_t) p, (int16_t) (p >> 16),
			         (int16_t) q, (int16_t) (q >> 16), rgb);
		}
	}
}

void gfx_text(int x, int y, const char *text)
{
	RenderBuffer *b = &rb[cur_buf];
	if (next_prim + 2048 >= &b->prims[PRIM_BYTES])
		return;
	next_prim = (uint8_t *) FntSort(&b->ot[Z_HUD], next_prim, x, y, text);
}

/* The same in a colour: FntSort leaves its sprites unshaded, one after the
 * other in next_prim, so shade them. */
void gfx_text_rgb(int x, int y, const char *text, uint32_t rgb)
{
	SPRT_8 *s = (SPRT_8 *) next_prim;
	gfx_text(x, y, text);
	for (; (uint8_t *) (s + 1) <= next_prim; s++) {
		setRGB0(s, rgb & 0xff, (rgb >> 8) & 0xff, (rgb >> 16) & 0xff);
		setShadeTex(s, 0);
	}
}

void gfx_text_centre(int y, const char *text, uint32_t rgb)
{
	gfx_text_rgb(SCREEN_W / 2 - 4 * (int) __builtin_strlen(text), y, text, rgb);
}

/* Words in the PC game's own line font: capitals and digits, size pixels
 * square, centred on cx. */
#include "font_table.h"
void gfx_letters(int z, int cx, int y, int size, const char *text, uint32_t rgb)
{
	int pitch = size + (size * 2 + 2) / 5;
	int x = cx - (pitch * (int) __builtin_strlen(text) - (pitch - size)) / 2;
	for (; *text; text++, x += pitch) {
		int c = *text >= 'A' && *text <= 'Z' ? *text - 'A'
		      : *text >= '0' && *text <= '9' ? *text - '0' + 26 : -1;
		if (c < 0)
			continue;
		const uint8_t *f = &font_strips[font_at[c]];
		for (int n; (n = *f++) != 0; f += n * 2)
			for (int i = 0; i < n - 1; i++) {
				const uint8_t *p = f + i * 2;
				gfx_line(z, x + (p[0] * size + 60) / 120, y + (p[1] * size + 60) / 120,
				         x + (p[2] * size + 60) / 120, y + (p[3] * size + 60) / 120, rgb);
			}
	}
}

/* A half-transparent black panel. Blending mode 0 is half of each; then
 * back to mode 1, additive, for everything else. */
void gfx_shade(int z, int x, int y, int w, int h)
{
	uint32_t *p = (uint32_t *) gfx_prim(z, 24);
	if (!p)
		return;
	p[1] = 0xe1000000 | (1 << 9) | getTPage(0, 0, 0, 0);
	p[2] = 0x62000000;
	p[3] = ((uint32_t) y << 16) | (x & 0xffff);
	p[4] = ((uint32_t) h << 16) | w;
	p[5] = 0xe1000000 | (1 << 9) | getTPage(0, 1, 0, 0);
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

#define MAX_CIRCLE_SEGS 64

/* A round outline on the screen (GPU command 0x48 + 2): centre in pixels,
 * radius in sixteenths. The points go to xy as well, first one repeated. */
static void screen_circle(int z, int sx, int sy, int sr16, uint32_t rgb, int segments,
                          uint32_t *xy)
{
	uint32_t *p = (uint32_t *) gfx_prim(z, (segments + 4) * 4);
	for (int i = 0; i <= segments; i++) {
		int a = ((i * 4096) / segments) & 4095;
		int px = sx + ((icos(a) * sr16 + (1 << 15)) >> 16);
		int py = sy + ((isin(a) * sr16 + (1 << 15)) >> 16);
		xy[i] = ((uint32_t) py << 16) | (px & 0xffff);
		if (p)
			p[2 + i] = xy[i];
	}
	if (!p)
		return;
	setlen(p, segments + 3);
	p[1] = 0x4a000000 | rgb;
	p[segments + 3] = 0x55555555;
	gfx_lines += segments;
}

/* A ring lying on the play plane, r in world units 20.12: an ellipse when
 * the view is tilted. */
void gfx_circle(int z, int x, int y, int r, uint32_t rgb, int segments)
{
	uint32_t xy[MAX_CIRCLE_SEGS + 1];
	int sx, sy, sr = r >> PX_SHIFT;
	if (view_tilt)
		sr += sr >> 1;   /* the zoom, for the test below */
	project(x, y, &sx, &sy);
	if (sx + sr < 0 || sx - sr >= SCREEN_W || sy + sr < 0 || sy - sr >= SCREEN_H)
		return;
	if (segments > MAX_CIRCLE_SEGS)
		segments = MAX_CIRCLE_SEGS;
	if (!view_tilt) {
		screen_circle(z, sx, sy, r >> (PX_SHIFT - 4), rgb, segments, xy);
		return;
	}

	uint32_t *p = (uint32_t *) gfx_prim(z, (segments + 4) * 4);
	if (!p)
		return;
	setlen(p, segments + 3);
	p[1] = 0x4a000000 | rgb;
	int x8 = x >> (PX_SHIFT - 3), y8 = y >> (PX_SHIFT - 3), r8 = r >> (PX_SHIFT - 3);
	for (int i = 0; i <= segments; i++) {
		int a = ((i * 4096) / segments) & 4095;
		p[2 + i] = view_project_8ths(x8 + ((icos(a) * r8) >> FX),
		                             y8 + ((isin(a) * r8) >> FX), 0);
	}
	p[segments + 3] = 0x55555555;
	gfx_lines += segments;
}

/* A sphere of radius r (world 20.12) centred height world pixels above the
 * play plane: from any angle its outline is round. solid adds the inside,
 * clear in the middle and lit towards the rim, and the ring where it cuts
 * its own middle, which shows the tilt. */
void gfx_sphere(int z, int x, int y, int r, int height, uint32_t rgb, int segments, int solid)
{
	uint32_t xy[MAX_CIRCLE_SEGS + 1];
	uint32_t c = project_z(x, y, -height);
	int sx = (int16_t) c, sy = (int16_t) (c >> 16), r8 = r >> (PX_SHIFT - 3), sr16 = r8 * 2;
	if (view_tilt) {
		/* Size on screen: screen distance over distance from the eye. */
		int away = (VIEW_DIST << 3)
		         - ((TILT_S * ((y >> (PX_SHIFT - 3)) - (view_cy << 3)) + TILT_C * height * 8) >> FX);
		if (away < 256)
			return;
		sr16 = (r8 * TILT_H * 16) / away;
	}
	int sr = sr16 >> 4;
	if (sx + sr < 0 || sx - sr >= SCREEN_W || sy + sr < 0 || sy - sr >= SCREEN_H)
		return;
	segments = imin(segments, MAX_CIRCLE_SEGS) & ~1;
	screen_circle(z, sx, sy, sr16, rgb, segments, xy);
	if (!solid || !view_3d)
		return;

	uint32_t c_rim = rgb_scale(rgb, 88);
	for (int i = 0; i < segments; i += 2) {   /* two triangles of the fan each */
		uint32_t *p = (uint32_t *) gfx_prim(z, 36);
		if (!p)
			return;
		setlen(p, 8);
		p[1] = POLY_G4_SEMI | c_rim; p[2] = xy[i];
		p[3] = 0;                    p[4] = c;
		p[5] = c_rim;                p[6] = xy[i + 1];
		p[7] = c_rim;                p[8] = xy[i + 2];
	}
	if (view_tilt)
		gfx_circle(z, x, y, r, rgb_scale(rgb, 110), segments);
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
 * for walls without a cap (concave outlines). While the game sheds load,
 * the cap, the uprights and the far sides are left out. */
#define MAX_SOLID_VERTS 16

/* Packets for one shape, chained straight into the ordering table: one
 * store to link each, not a read-modify-write of two tags as addPrim does. */
#define PUT_TAG(tag, len) (*(tag) = ((uint32_t) (len) << 24) | link, \
                           link = (uint32_t) (tag) & 0xffffff)

static uint32_t *put_strips(uint32_t *w, uint32_t *plink, const uint32_t *xy,
                            const uint8_t *strips, uint32_t rgb)
{
	uint32_t link = *plink;
	for (int n; (n = *strips++) != 0; ) {
		uint32_t *tag = w++;
		*w++ = 0x4a000000 | rgb;
		gfx_lines += n - 1;
		do {
			*w++ = xy[*strips++];
		} while (--n);
		*w++ = 0x55555555;
		PUT_TAG(tag, w - tag - 1);
	}
	*plink = link;
	return w;
}

void gfx_solid(int z, int n, const int *wx, const int *wy, const uint8_t *strips,
               const uint8_t (*edges)[2], int nedges, int cx, int cy, int height,
               uint32_t rgb)
{
	uint32_t top[MAX_SOLID_VERTS], base[MAX_SOLID_VERTS];
	RenderBuffer *b = &rb[cur_buf];
	/* Walls, caps and uprights, plus at most 32 strip points twice over. */
	if (n > MAX_SOLID_VERTS ||
	    next_prim + (nedges * 14 + n * 4 + 100) * 4 > &b->prims[PRIM_BYTES]) {
		gfx_prims_dropped++;
		return;
	}

	int cap = height > 0 && !shed_load;   /* a negative height: walls only, no cap */
	if (height < 0)
		height = -height;
	for (int i = 0; i < n; i++) {
		int x8 = wx[i] >> (PX_SHIFT - 3), y8 = wy[i] >> (PX_SHIFT - 3);
		base[i] = view_project_8ths(x8, y8, 0);
		top[i]  = view_project_8ths(x8, y8, -height << 3);
	}

	/* The sides stay even while shedding load: without them the shapes turn
	 * into flat outlines. But then only the near ones are drawn, those not
	 * behind the middle on screen, and brighter. */
	uint32_t c_top = POLY_G4_SEMI | rgb_scale(rgb, shed_load ? 140 : 72);
	uint32_t c_base = rgb_scale(rgb, shed_load ? 40 : 8);
	int near = -0x7fffffff;
	if (shed_load)
		near = 2 * ((int32_t) project_z(cx, cy, 0) >> 16) - 4;

	uint32_t *w = (uint32_t *) next_prim, *tag = 0;
	uint32_t link = b->ot[z] & 0xffffff;
	int len = 0;
	for (int k = 0; k < nedges; k++) {
		int i = edges[k][0], j = edges[k][1];
		if (((int32_t) base[i] >> 16) + ((int32_t) base[j] >> 16) < near)
			continue;
		if (len == 0)
			tag = w++;
		w[0] = c_top;  w[1] = top[i];
		w[2] = c_top;  w[3] = top[j];
		w[4] = c_base; w[5] = base[i];
		w[6] = c_base; w[7] = base[j];
		w += 8;
		if ((len += 8) == 16) {   /* two to a packet, what the GPU's FIFO holds */
			PUT_TAG(tag, 16);
			len = 0;
		}
	}
	if (len)
		PUT_TAG(tag, len);

	if (cap) {
		uint32_t c_cap = POLY_F3_SEMI | rgb_scale(rgb, 32);
		uint32_t mid = project_z(cx, cy, -height);
		len = 0;
		for (int k = 0; k < nedges; k++) {
			if (len == 0)
				tag = w++;
			w[0] = c_cap; w[1] = mid; w[2] = top[edges[k][0]]; w[3] = top[edges[k][1]];
			w += 4;
			if ((len += 4) == 16) {
				PUT_TAG(tag, 16);
				len = 0;
			}
		}
		if (len)
			PUT_TAG(tag, len);
	}

	uint32_t c_low = rgb_scale(rgb, 110);
	w = put_strips(w, &link, top, strips, rgb);
	w = put_strips(w, &link, base, strips, c_low);
	if (!shed_load) {
		len = 0;
		for (int i = 0; i < n; i++) {
			if (len == 0)
				tag = w++;
			w[0] = 0x42000000 | c_low; w[1] = top[i]; w[2] = base[i];
			w += 3;
			if ((len += 3) == 15) {
				PUT_TAG(tag, 15);
				len = 0;
			}
		}
		if (len)
			PUT_TAG(tag, len);
		gfx_lines += n;
	}
	b->ot[z]  = (b->ot[z] & 0xff000000) | link;
	next_prim = (uint8_t *) w;
}
