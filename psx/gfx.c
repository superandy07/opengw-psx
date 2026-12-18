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

/* The plane is turned VIEW_TILT about the screen's x axis, far side up, and
 * sits VIEW_DIST in front of the eye; the projection distance is the same,
 * so things level with the camera's look point keep their 2D size. */
#define VIEW_TILT  398    /* 4096 = full turn: ~35 degrees */
#define VIEW_DIST  320
#define VIEW_OFY   140    /* look point on screen: a bit low, to see further ahead */

int view_3d;
static int view_cx, view_cy;      /* look point, world pixels */
static int ext_left, ext_right, ext_top, ext_bottom;

void view_set_3d(int on)
{
	view_3d = on;
	if (!on)
		return;
	int c = icos(VIEW_TILT), s = isin(VIEW_TILT);   /* 4.12 */
	/* Rotation about x: (x, y, 0) -> (x, y cos, -y sin). */
	MATRIX m = { { { 4096, 0, 0 }, { 0, (int16_t) c, (int16_t) s }, { 0, (int16_t) -s, (int16_t) c } },
	             { 0, 0, VIEW_DIST } };
	__asm__ volatile("" ::: "memory");   /* the SDK macros read m behind GCC's back */
	gte_SetRotMatrix(&m);
	gte_SetTransMatrix(&m);
	gte_SetGeomOffset(SCREEN_W / 2, VIEW_OFY);
	gte_SetGeomScreen(VIEW_DIST);

	/* World rows at the top and bottom screen edges: solve
	 * s = H y cos / (D - y sin) for y, with H = D. */
	int top = -VIEW_OFY, bottom = SCREEN_H - VIEW_OFY;
	ext_top    = (top * VIEW_DIST * 64) / ((VIEW_DIST * c + top * s) >> 6);
	ext_bottom = (bottom * VIEW_DIST * 64) / ((VIEW_DIST * c + bottom * s) >> 6);
	/* Widest at the far (top) edge. */
	int z_far = VIEW_DIST - ((ext_top * s) >> 12);
	ext_right = ((SCREEN_W / 2) * z_far) / VIEW_DIST;
	ext_left  = -ext_right;
}

void view_begin(void)
{
	view_cx = cam_x + SCREEN_W / 2;
	view_cy = cam_y + SCREEN_H / 2;
}

/* RTPS on (x, y, 0), straight from and to CPU registers. (The SDK's
 * gte_ldv0 reads an SVECTOR through memory the compiler doesn't know the
 * asm reads, so it may never store it.) */
uint32_t view_project_px(int px, int py)
{
	uint32_t vxy = ((uint32_t) (py - view_cy) << 16) | ((px - view_cx) & 0xffff);
	uint32_t r;
	__asm__ volatile(
		"mtc2  %1, $0\n\t"
		"mtc2  $zero, $1\n\t"
		"nop\n\t"
		"nop\n\t"
		"cop2  0x0180001\n\t"   /* RTPS, sf = 1 */
		"mfc2  %0, $14\n\t"      /* SXY2: waits for the GTE */
		"nop\n\t"
		: "=r" (r) : "r" (vxy));
	return r;
}

void view_extent(int *left, int *right, int *top, int *bottom)
{
	if (!view_3d) {
		*left = cam_x; *right = cam_x + SCREEN_W;
		*top  = cam_y; *bottom = cam_y + SCREEN_H;
		return;
	}
	*left = view_cx + ext_left;  *right  = view_cx + ext_right;
	*top  = view_cy + ext_top;   *bottom = view_cy + ext_bottom;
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
	if (view_3d)
		sr *= 2;   /* nearer things look bigger: cull loosely */
	if (sx + sr < 0 || sx - sr >= SCREEN_W || sy + sr < 0 || sy - sr >= SCREEN_H)
		return;
	if (segments > 120)
		segments = 120;

	uint32_t *p = (uint32_t *) gfx_prim(z, (segments + 4) * 4);
	if (!p)
		return;
	setlen(p, segments + 3);
	p[1] = 0x4a000000 | rgb;
	int step = 4096 / segments;
	for (int i = 0; i <= segments; i++) {
		int a = (i * step) & 4095;
		if (view_3d) {
			p[2 + i] = view_project_px((x >> PX_SHIFT) + ((icos(a) * (r >> PX_SHIFT)) >> FX),
			                           (y >> PX_SHIFT) + ((isin(a) * (r >> PX_SHIFT)) >> FX));
			continue;
		}
		int px = sx + ((icos(a) * sr) >> FX);
		int py = sy + ((isin(a) * sr) >> FX);
		p[2 + i] = ((uint32_t) py << 16) | (px & 0xffff);
	}
	p[segments + 3] = 0x55555555;
	gfx_lines += segments;
}
