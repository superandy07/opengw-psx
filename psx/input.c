/*
 * Controller input: DualShock sticks in analog mode, D-pad and face buttons
 * otherwise.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include <psxapi.h>
#include <hwregs_c.h>
#include "game.h"

/* The controller is read straight from the SIO port once a frame instead of
 * through the BIOS pad driver, because a DualShock (and DuckStation's Analog
 * Controller) starts in digital mode, with no stick data, and only config
 * commands, which the BIOS driver can't send, switch it to analog from the
 * game. Protocol: nocash PSX specs, "Controllers and Memory Cards". */

static uint8_t  pad_rx[24];      /* [0] open bus, [1] id, [2] 0x5a, [3..] data */
static int      pad_rx_len;
static uint16_t pad_prev;
static int      analog_tries, analog_wait;
int input_digital;   /* a pad is connected but sends no stick data */

#define STICK_DEAD 28

static void spin(int n)
{
	for (volatile int i = 0; i < n; i++)
		;
}

/* The controller and the memory card in slot 1 share this port: the first
 * byte sent says which of them should answer. memcard.c uses these too. */
void port_select(void)
{
	SIO_CTRL(0) = 0x1003;             /* TX on, /JOY1 low, /ACK IRQ latch on */
	spin(200);                        /* ~20 us before the first byte */
}

void port_deselect(void)
{
	SIO_CTRL(0) = 0;                  /* /JOY1 high */
	spin(200);
}

/* One byte each way. Returns 0 if the device didn't pulse /ACK afterwards,
 * which ends the reply (or means nothing is plugged in). wait is how many
 * polls to give it; 0 = don't look, for a last byte. */
int port_byte(uint8_t tx, uint8_t *rx, int wait)
{
	while (!(SIO_STAT(0) & 0x0001))   /* TX ready */
		;
	SIO_DATA(0) = tx;
	while (!(SIO_STAT(0) & 0x0002))   /* RX has the byte clocked back */
		;
	*rx = SIO_DATA(0);
	while (wait-- > 0) {
		if (SIO_STAT(0) & 0x0200) {   /* /ACK seen (latched with CTRL.12) */
			/* The latch won't clear while the pulse, a few us, lasts. */
			for (int t = 0; t < 100 && (SIO_STAT(0) & 0x0080); t++)
				;
			SIO_CTRL(0) = 0x1013;     /* port 1 selected, acknowledge */
			return 1;
		}
	}
	return 0;
}

#define PAD_WAIT 1500

/* Select port 1, send tx (padded with zeros), read the pad's whole reply. The
 * low half of its id byte says how long that is, in 16-bit units after the
 * first three bytes. The last byte gets no /ACK, and waiting for one to time
 * out took 3% of every frame. Returns the number of bytes received. */
static int pad_exchange(const uint8_t *tx, int ntx, uint8_t *rx, int max)
{
	port_select();
	int n = 0;
	while (n < max) {
		int last = n >= 4 && n == 2 + 2 * ((rx[1] & 15) ? (rx[1] & 15) : 16);
		int more = port_byte(n < ntx ? tx[n] : 0, &rx[n], last ? 0 : PAD_WAIT);
		n++;
		if (!more)
			break;
	}
	port_deselect();
	return n;
}

/* Config mode: analog on and locked (so the ANALOG button can't turn it off
 * mid-game), then back out. Pads without config mode just ignore it. */
static void pad_force_analog(void)
{
	static const uint8_t enter[] = { 0x01, 0x43, 0x00, 0x01, 0x00 };
	static const uint8_t mode[]  = { 0x01, 0x44, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00, 0x00 };
	static const uint8_t leave[] = { 0x01, 0x43, 0x00, 0x00, 0x5a, 0x5a, 0x5a, 0x5a, 0x5a };
	uint8_t rx[24];
	pad_exchange(enter, sizeof(enter), rx, sizeof(rx));
	pad_exchange(mode,  sizeof(mode),  rx, sizeof(rx));
	pad_exchange(leave, sizeof(leave), rx, sizeof(rx));
}

void input_init(void)
{
	/* Keep the SIO's /ACK interrupt from reaching the CPU: it's polled. */
	EnterCriticalSection();
	IRQ_MASK &= ~(1 << 7);
	ExitCriticalSection();

	SIO_CTRL(0) = 0x0040;   /* reset */
	SIO_MODE(0) = 0x000d;   /* 8 bits, no parity, x1 */
	SIO_BAUD(0) = 0x0088;   /* 250 kHz */
	SIO_CTRL(0) = 0;
}

static void pad_poll(void)
{
	static const uint8_t poll[] = { 0x01, 0x42, 0x00, 0x00, 0x00 };
	pad_rx_len = pad_exchange(poll, sizeof(poll), pad_rx, sizeof(pad_rx));

	/* A digital reply (id 0x41) from a pad that might be a DualShock: try
	 * config mode a few times, a second apart. */
	if (pad_rx_len >= 5 && pad_rx[1] == 0x41 && pad_rx[2] == 0x5a) {
		if (analog_tries < 3 && ++analog_wait >= 60) {
			analog_wait = 0;
			analog_tries++;
			pad_force_analog();
		}
	} else if (pad_rx_len < 5) {
		analog_tries = analog_wait = 0;   /* unplugged: try again on the next pad */
	}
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
	in->mx = in->my = in->fx = in->fy = 0;
	in->move_full = 1;
	in->held = in->pressed = 0;

	pad_poll();
	input_digital = 0;
	if (pad_rx_len < 5 || pad_rx[2] != 0x5a)
		return;
	int type = pad_rx[1] >> 4;
	if (type != PAD_ID_DIGITAL && type != PAD_ID_ANALOG_STICK && type != PAD_ID_ANALOG)
		return;
	int analog = (type != PAD_ID_DIGITAL) && pad_rx_len >= 9;
	input_digital = !analog;

	uint16_t btn = pad_rx[3] | (pad_rx[4] << 8);
	uint16_t held = ~btn;
	in->held    = held;
	in->pressed = held & ~pad_prev;
	pad_prev    = held;

	/* Face buttons fire unless L2 is held (L2 + button = debug keys). */
	buttons_dir(held, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, &in->mx, &in->my);
	if (!(held & PAD_L2))
		buttons_dir(held, PAD_TRIANGLE, PAD_CROSS, PAD_SQUARE, PAD_CIRCLE, &in->fx, &in->fy);

	if (analog) {
		int x, y, len;
		len = stick(pad_rx[7], pad_rx[8], &x, &y);   /* left stick */
		if (len) {
			in->mx = x;
			in->my = y;
			in->move_full = len > F(0.6);  /* PC: half speed below 60% */
		}
		if (stick(pad_rx[5], pad_rx[6], &x, &y)) {   /* right stick */
			in->fx = x;
			in->fy = y;
		}
	}
}
