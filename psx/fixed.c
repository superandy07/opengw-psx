/*
 * Fixed-point helpers.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include "game.h"

static uint32_t rng_state = 0x1234567;

uint32_t rnd(void)
{
	rng_state = rng_state * 1103515245u + 12345u;
	return rng_state >> 16;
}

/* Radians (20.12) to the 4096-steps-per-turn angle isin/icos take. */
static inline int to_turns(int a) { return ((a * 652) >> FX) & 4095; }

int fsin(int a) { return isin(to_turns(wrap_angle(a))); }
int fcos(int a) { return icos(to_turns(wrap_angle(a))); }

int wrap_angle(int a)
{
	while (a < 0)
		a += TWO_PI;
	while (a >= TWO_PI)
		a -= TWO_PI;
	return a;
}

int vec_unit(int dx, int dy, int *ux, int *uy)
{
	/* Work in 26.6 so squares of arena-sized distances fit in 32 bits. */
	int x6 = dx >> 6, y6 = dy >> 6;
	int len6 = SquareRoot0(x6 * x6 + y6 * y6);
	if (len6 == 0) {
		*ux = *uy = 0;
		return 0;
	}
	*ux = (x6 << FX) / len6;
	*uy = (y6 << FX) / len6;
	return len6 << 6;
}

int vec_len_small(int x, int y)
{
	return SquareRoot12((x * x + y * y) >> FX);
}

void clamp2d(int *x, int *y, int max)
{
	int len = vec_len_small(*x, *y);
	if (len > max && len > 0) {
		*x = (*x * max) / len;
		*y = (*y * max) / len;
	}
}

int arena_clamp(int *x, int *y, int r)
{
	int hit = 0;
	if (*x < r)                 { *x = r;            hit |= 1; }
	else if (*x > ARENA_WF - r) { *x = ARENA_WF - r; hit |= 1; }
	if (*y < r)                 { *y = r;            hit |= 2; }
	else if (*y > ARENA_HF - r) { *y = ARENA_HF - r; hit |= 2; }
	return hit;
}

/* atan2 in radians (20.12), in [0, 2pi). Octant reduction plus
 * atan(z) ~ z * (pi/4 + 0.273 * (1 - z)) for 0 <= z <= 1, good to ~0.004 rad.
 * PSn00bSDK has no atan2 of its own. */
int fatan2(int y, int x)
{
	int ax = iabs(x), ay = iabs(y);
	if (ax == 0 && ay == 0)
		return 0;
	/* Scale down so z's numerator can't overflow. */
	while (ax > 0x7ffff || ay > 0x7ffff) {
		ax >>= 1;
		ay >>= 1;
	}
	int z, a;
	if (ay <= ax) {
		z = (ay << FX) / ax;
		a = (z * (3217 + ((1118 * (ONE - z)) >> FX))) >> FX;
	} else {
		z = (ax << FX) / ay;
		a = HALF_PI - ((z * (3217 + ((1118 * (ONE - z)) >> FX))) >> FX);
	}
	if (x < 0)
		a = (TWO_PI / 2) - a;
	if (y < 0)
		a = TWO_PI - a;
	return wrap_angle(a);
}

/* a1 - a2, wrapped into (-pi, pi] (mathutils::diffAngles). */
int diff_angle(int a1, int a2)
{
	int d = wrap_angle(a1) - wrap_angle(a2);
	if (d >= TWO_PI / 2)
		d -= TWO_PI;
	else if (d <= -TWO_PI / 2)
		d += TWO_PI;
	return d;
}
