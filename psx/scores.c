/*
 * High score table: ten scores with three initials, as in the PC game's
 * highscore.cpp, kept on the memory card.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include <string.h>
#include "game.h"

#define MAGIC 0x3153574f   /* "OWS1" */

typedef union {
	struct {
		uint32_t magic;
		Score    table[NUM_SCORES];
	} s;
	uint8_t bytes[CARD_FRAME];
} SaveData;

Score scores[NUM_SCORES];
int   scores_card = CARD_NONE;
static uint8_t unsaved[NUM_SCORES];   /* made here and not on the card yet */

static int insert(const Score *s, int is_unsaved)
{
	for (int i = 0; i < NUM_SCORES; i++) {
		if (s->score <= scores[i].score)
			continue;                 /* a tie goes below the older score */
		for (int j = NUM_SCORES - 1; j > i; j--) {
			scores[j]  = scores[j - 1];
			unsaved[j] = unsaved[j - 1];
		}
		scores[i]  = *s;
		unsaved[i] = is_unsaved;
		return i;
	}
	return -1;
}

int scores_qualifies(int score) { return score > scores[NUM_SCORES - 1].score; }

int scores_add(const char *name, int score)
{
	Score s = { .score = score };
	memcpy(s.name, name, 3);
	return insert(&s, 1);
}

int scores_unsaved(void)
{
	for (int i = 0; i < NUM_SCORES; i++)
		if (unsaved[i])
			return 1;
	return 0;
}

/* Take the card's table and add the scores made here that aren't on it.
 * With no file on the card, keep what we have: it all goes on it. */
static int merge_from_card(void)
{
	SaveData d;
	int r = card_load(&d);
	if (r != CARD_OK)
		return r;
	if (d.s.magic != MAGIC)
		return CARD_NO_FILE;

	Score   mine[NUM_SCORES];
	uint8_t mine_unsaved[NUM_SCORES];
	memcpy(mine, scores, sizeof(mine));
	memcpy(mine_unsaved, unsaved, sizeof(mine_unsaved));
	memset(scores, 0, sizeof(scores));
	memset(unsaved, 0, sizeof(unsaved));
	for (int i = 0; i < NUM_SCORES; i++) {
		d.s.table[i].name[3] = 0;
		insert(&d.s.table[i], 0);
	}
	for (int i = 0; i < NUM_SCORES; i++) {
		/* Already there: a save that failed part-way got this far. */
		int there = 0;
		for (int j = 0; j < NUM_SCORES; j++)
			there |= !unsaved[j] && !memcmp(&mine[i], &scores[j], sizeof(Score));
		if (mine_unsaved[i] && !there)
			insert(&mine[i], 1);
	}
	return CARD_OK;
}

void scores_load(void)
{
	scores_card = merge_from_card();
}

/* Reads the card first, always: it may not be the one that was in at the
 * start, and its scores shouldn't be lost. */
void scores_save(void)
{
	int r = merge_from_card();
	if (r == CARD_OK || r == CARD_NO_FILE) {
		SaveData d;
		memset(&d, 0, sizeof(d));
		d.s.magic = MAGIC;
		memcpy(d.s.table, scores, sizeof(scores));
		r = card_save(&d);
		if (r == CARD_OK)
			memset(unsaved, 0, sizeof(unsaved));
	}
	scores_card = r;
}
