/*
 * Memory card, slot 1: a one-block save file.
 *
 * Talks to the card straight over the controller port, as input.c does with
 * the pad: the BIOS card driver needs the port's interrupt and its own pad
 * polling, which this game turns off. Protocol and file system: nocash PSX
 * specs, "Controllers and Memory Cards".
 *
 * A card is 1024 frames of 128 bytes, in 16 blocks of 64. Block 0 is the
 * directory: frame 0 a header, frames 1-15 an entry for each other block.
 *
 * It never formats a card, and only ever writes to its own block and that
 * block's directory entry.
 *
 * Licence: GPL-3.0, same as OpenGW.
 */
#include <string.h>
#include "game.h"

/* Region, product code and a name of up to 8 letters, as the BIOS expects. */
#define FILE_NAME  "BAOPGW-00001SCORES"
#define FILE_TITLE "OPENGW HIGH SCORES"

#define CARD_WAIT  40000   /* polls for /ACK: slow cards take over 1 ms at times */
#define TRIES      3

static int exchange(const uint8_t *tx, uint8_t *rx, int n)
{
	port_select();
	int i = 0;
	while (i < n) {
		/* An empty slot never answers the first byte: don't wait long. */
		int wait = i == n - 1 ? 0 : i == 0 ? 1500 : CARD_WAIT;
		int more = port_byte(tx[i], &rx[i], wait);
		i++;
		if (!more)
			break;
	}
	port_deselect();
	return i;
}

static int failed(int got)   /* got: how far the last try went */
{
	return got <= 1 ? CARD_NONE : CARD_ERROR;
}

static int read_frame(int frame, uint8_t *data)
{
	uint8_t tx[140] = { 0x81, 'R', 0, 0, frame >> 8, frame & 0xff }, rx[140];
	int got = 0;
	for (int t = 0; t < TRIES; t++) {
		if (t)
			VSync(0);
		got = exchange(tx, rx, 140);
		if (got < 140 || rx[2] != 0x5a || rx[3] != 0x5d ||
		    rx[8] != tx[4] || rx[9] != tx[5] || rx[139] != 'G')
			continue;
		uint8_t sum = rx[8] ^ rx[9];
		for (int i = 0; i < CARD_FRAME; i++)
			sum ^= rx[10 + i];
		if (sum != rx[138])
			continue;
		memcpy(data, &rx[10], CARD_FRAME);
		return CARD_OK;
	}
	return failed(got);
}

static int write_frame(int frame, const uint8_t *data)
{
	uint8_t tx[138] = { 0x81, 'W', 0, 0, frame >> 8, frame & 0xff }, rx[138];
	uint8_t sum = tx[4] ^ tx[5];
	for (int i = 0; i < CARD_FRAME; i++)
		sum ^= tx[6 + i] = data[i];
	tx[134] = sum;
	int got = 0;
	for (int t = 0; t < TRIES; t++) {
		got = exchange(tx, rx, 138);
		VSync(0);            /* the card is busy storing it for some ms */
		VSync(0);
		if (got == 138 && rx[137] == 'G') {
			uint8_t back[CARD_FRAME];
			int r = read_frame(frame, back);
			if (r != CARD_OK)
				return r;
			if (!memcmp(back, data, CARD_FRAME))
				return CARD_OK;
		}
	}
	return failed(got);
}

static uint8_t frame_sum(const uint8_t *f)
{
	uint8_t sum = 0;
	for (int i = 0; i < CARD_FRAME - 1; i++)
		sum ^= f[i];
	return sum;
}

/* The file's block, 1-15, or 0 if it isn't there; *room is then a free block,
 * or 0. */
static int find_file(int *block, int *room)
{
	uint8_t f[CARD_FRAME];
	*block = *room = 0;
	int r = read_frame(0, f);
	if (r != CARD_OK)
		return r;
	if (f[0] != 'M' || f[1] != 'C' || frame_sum(f) != f[127])
		return CARD_UNFORMATTED;
	for (int b = 1; b <= 15; b++) {
		if ((r = read_frame(b, f)) != CARD_OK)
			return r;
		if (frame_sum(f) != f[127])
			continue;                    /* damaged entry: leave it alone */
		if (f[0] == 0x51 && !strncmp((char *) &f[10], FILE_NAME, 21)) {
			*block = b;
			return CARD_OK;
		}
		if ((f[0] & 0xf0) == 0xa0 && !*room)
			*room = b;                   /* free, or deleted */
	}
	return CARD_OK;
}

/* Two copies of the data, at frames 2 and 3 of the block: if the card is
 * pulled out during a save, one of them is still whole. The last byte is
 * its checksum, with a constant mixed in so an empty frame doesn't pass. */
#define SUM_SALT 0xa5

int card_load(void *data)
{
	int block, room, r = find_file(&block, &room);
	if (r != CARD_OK)
		return r;
	if (!block)
		return CARD_NO_FILE;
	uint8_t f[CARD_FRAME];
	for (int copy = 0; copy < 2; copy++) {
		r = read_frame(block * 64 + 2 + copy, f);
		if (r == CARD_NONE)
			return r;
		if (r == CARD_OK && (frame_sum(f) ^ SUM_SALT) == f[127]) {
			memcpy(data, f, CARD_FRAME);
			return CARD_OK;
		}
	}
	/* Unreadable is an error; readable but damaged is as good as no file. */
	return r == CARD_OK ? CARD_NO_FILE : r;
}

/* The ship, for the BIOS card manager. . is black, o dim, # white. */
static const char icon[16][17] = {
	"................",
	".....oooooo.....",
	"...oo......oo...",
	"..o..........o..",
	"..o.##....##.o..",
	".o..##....##..o.",
	".o.##......##.o.",
	".o.##......##.o.",
	".o.###....###.o.",
	".o..###..###..o.",
	".o...######...o.",
	"..o...####...o..",
	"..o....##....o..",
	"...oo......oo...",
	".....oooooo.....",
	"................",
};

static void title_frame(uint8_t *f)
{
	memset(f, 0, CARD_FRAME);
	f[0] = 'S'; f[1] = 'C';
	f[2] = 0x11;                         /* one still icon */
	f[3] = 1;                            /* blocks */
	uint8_t *t = &f[4];                  /* title: full-width Shift-JIS */
	for (const char *s = FILE_TITLE; *s; s++) {
		int c = *s == ' ' ? 0x8140 : 0x8260 + (*s - 'A');
		*t++ = c >> 8;
		*t++ = c & 0xff;
	}
	uint16_t *clut = (uint16_t *) &f[0x60];
	clut[0] = 0x0400;                    /* very dark blue: 0 is transparent */
	clut[1] = 0x7e88;                    /* shield blue */
	clut[2] = 0x7fff;
}

static void icon_frame(uint8_t *f)
{
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < 16; x += 2) {
			int v = 0;
			for (int i = 0; i < 2; i++) {
				char c = icon[y][x + i];
				v |= (c == 'o' ? 1 : c == '#' ? 2 : 0) << (i * 4);
			}
			f[y * 8 + x / 2] = v;
		}
}

int card_save(const void *data)
{
	int block, room, r = find_file(&block, &room);
	if (r != CARD_OK)
		return r;
	int create = !block;
	if (create && !(block = room))
		return CARD_FULL;

	uint8_t f[CARD_FRAME] __attribute__((aligned(4)));
	int base = block * 64;
	if (create) {
		title_frame(f);
		if ((r = write_frame(base, f)) != CARD_OK)
			return r;
		icon_frame(f);
		if ((r = write_frame(base + 1, f)) != CARD_OK)
			return r;
	}
	memcpy(f, data, CARD_FRAME);
	f[127] = frame_sum(f) ^ SUM_SALT;
	for (int copy = 0; copy < 2; copy++)
		if ((r = write_frame(base + 2 + copy, f)) != CARD_OK)
			return r;
	if (create) {
		/* The directory entry last, so a half-made file never shows. */
		memset(f, 0, CARD_FRAME);
		f[0] = 0x51;                     /* in use, first and only block */
		f[5] = 8192 >> 8;                /* size */
		f[8] = f[9] = 0xff;              /* no next block */
		strcpy((char *) &f[10], FILE_NAME);
		f[127] = frame_sum(f);
		if ((r = write_frame(block, f)) != CARD_OK)
			return r;
	}
	return CARD_OK;
}
