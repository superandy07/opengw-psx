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
