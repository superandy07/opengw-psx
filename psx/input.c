/*
 * Controller input: DualShock sticks in analog mode, D-pad and face buttons
 * otherwise.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include <psxapi.h>
#include "game.h"

static uint8_t  pad_buf[2][34];
static uint16_t pad_prev;
int input_digital;   /* a pad is connected but sends no stick data */

#define STICK_DEAD 28

void input_init(void)
{
	InitPAD(pad_buf[0], 34, pad_buf[1], 34);
	StartPAD();
	ChangeClearPAD(0);
}

static void normalize(int *x, int *y)
{
	int len = vec_len_small(*x, *y);
	if (len > 0) {
		*x = (*x << FX) / len;
		*y = (*y << FX) / len;
	}
}

/* Returns the stick as a vector of length <= 1, and its length. */
static int stick(int raw_x, int raw_y, int *ox, int *oy)
{
	int x = raw_x - 128, y = raw_y - 128;
	if (x * x + y * y < STICK_DEAD * STICK_DEAD) {
		*ox = *oy = 0;
		return 0;
	}
	x = (x * ONE) / 127;
	y = (y * ONE) / 127;
	int len = vec_len_small(x, y);
	if (len > ONE) {
		normalize(&x, &y);
		len = ONE;
	}
	*ox = x;
	*oy = y;
	return len;
}

static void buttons_dir(uint16_t held, uint16_t up, uint16_t down,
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

void input_read(Input *in)
{
	PADTYPE *pad = (PADTYPE *) pad_buf[0];
	in->mx = in->my = in->fx = in->fy = 0;
	in->move_full = 1;
	in->held = in->pressed = 0;

	input_digital = 0;
	if (pad->stat != 0)
		return;
	if (pad->type != PAD_ID_DIGITAL && pad->type != PAD_ID_ANALOG_STICK &&
	    pad->type != PAD_ID_ANALOG)
		return;

	input_digital = pad->type == PAD_ID_DIGITAL;
	uint16_t held = ~pad->btn;
	in->held    = held;
	in->pressed = held & ~pad_prev;
	pad_prev    = held;

	/* Face buttons fire unless L2 is held (L2 + button = debug keys). */
	buttons_dir(held, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, &in->mx, &in->my);
	if (!(held & PAD_L2))
		buttons_dir(held, PAD_TRIANGLE, PAD_CROSS, PAD_SQUARE, PAD_CIRCLE, &in->fx, &in->fy);

	if (pad->type == PAD_ID_ANALOG_STICK || pad->type == PAD_ID_ANALOG) {
		int x, y, len;
		len = stick(pad->ls_x, pad->ls_y, &x, &y);
		if (len) {
			in->mx = x;
			in->my = y;
			in->move_full = len > F(0.6);  /* PC: half speed below 60% */
		}
		if (stick(pad->rs_x, pad->rs_y, &x, &y)) {
			in->fx = x;
			in->fy = y;
		}
	}
}
