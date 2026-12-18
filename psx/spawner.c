/*
 * Enemy spawning (spawner.cpp): a background trickle of enemies that grows
 * with the spawn index, plus swarm waves from the corners and rush waves
 * that appear in a ring around the player.
 *
 * Licence: GPL-3.0, same as OpenGW.
 */
#include "game.h"

#define MAX_SPAWN_INDEX 40
#define MAX_WAVES       6

/* PS1 limit, not in the PC game: the spawner holds back while this many
 * enemies are alive, which keeps big waves near a steady 60fps. Black hole
 * protons don't count against it and can still burst out past it. */
#define ENEMY_CAP       100

/* PC enemy counts used to size waves (enemies.hpp). The PS1 pools are
 * smaller, so big waves are cut short when a pool runs out, as on the PC. */
#define PC_GRUNTS   200
#define PC_WEAVERS  200
#define PC_SPINNERS 100
#define PC_MAYFLIES 400
#define PC_SNAKES   50
#define PC_HOLES    8
#define PC_REPULSORS 4

enum { WAVE_UNUSED, WAVE_SWARM, WAVE_RUSH };

typedef struct {
	int kind, type, count, timer;
} Wave;

static int room;   /* enemies the spawner may still add this frame */

static int spawn_capped(int type, int x, int y, int wave)
{
	if (room <= 0)
		return -1;
	int i = enemy_spawn(type, x, y, wave);
	if (i >= 0)
		room--;
	return i;
}

static Wave waves[MAX_WAVES];
static int  index16;          /* spawn index, 16.16 */
static int  last_index;
static int  check_timer, wait_timer, wave_timer;
static int  corner;

int spawner_index(void) { return index16 >> 16; }

void spawner_debug_advance(int steps)
{
	index16 = imin(MAX_SPAWN_INDEX << 16, index16 + (steps << 16));
}

void spawner_init(void)
{
	index16     = 0;
	last_index  = 0;
	check_timer = 100;
	wait_timer  = 50;
	wave_timer  = 0;
	for (int i = 0; i < MAX_WAVES; i++)
		waves[i].kind = WAVE_UNUSED;
}

/* Spawn one more of type if fewer than wanted are alive (spawnEntities). */
static void spawn_some(int type, int wanted)
{
	if (enemies_count(type) >= wanted)
		return;
	int x = F(15) + rnd_fixed(ARENA_WF - F(30));
	int y = F(15) + rnd_fixed(ARENA_HF - F(30));
	spawn_capped(type, x, y, 0);
}

static void new_wave(int kind, int type, int count)
{
	for (int i = 0; i < MAX_WAVES; i++) {
		Wave *w = &waves[i];
		if (w->kind == WAVE_UNUSED) {
			w->kind  = kind;
			w->type  = type;
			w->count = count;
			w->timer = 0;
			return;
		}
	}
}

static int waves_running(void)
{
	int n = 0;
	for (int i = 0; i < MAX_WAVES; i++)
		if (waves[i].kind != WAVE_UNUSED)
			n++;
	return n;
}

/* max(min, ceil(pc_count * progress) / div) */
static int wave_size(int min, int pc_count, int div)
{
	int n = ((pc_count * spawner_index()) + MAX_SPAWN_INDEX - 1) / MAX_SPAWN_INDEX;
	return imax(min, n / div);
}

/* ceil(rand * pc_count * progress), progress = index / 40 */
static int random_share(int pc_count)
{
	int n = (int) (rnd() % 1000) * pc_count * spawner_index();
	return (n + 1000 * MAX_SPAWN_INDEX - 1) / (1000 * MAX_SPAWN_INDEX);
}
static int holes_wanted(void)     { return random_share(PC_HOLES); }
static int repulsors_wanted(void) { return random_share(PC_REPULSORS) / 2; }

static void run_waves(void)
{
	const int margin = F(2);
	const int left = margin, right = ARENA_WF - margin;
	const int top = margin, bottom = ARENA_HF - margin;

	for (int i = 0; i < MAX_WAVES; i++) {
		Wave *w = &waves[i];
		if (w->kind == WAVE_UNUSED)
			continue;
		int id = i + 1;

		if (w->kind == WAVE_RUSH) {
			/* All at once, 40 units from the player in random directions. */
			if (player.state != ST_RUNNING)
				return;
			/* Whatever doesn't fit under the cap is dropped. */
			while (w->count-- > 0) {
				int a = rnd() & 4095;
				int x = player.x + 40 * icos(a) + rnd_signed(F(2));
				int y = player.y + 40 * isin(a) + rnd_signed(F(2));
				spawn_capped(w->type, x, y, id);
			}
		} else {
			/* Four at a time from the corners, every 11 frames. At the
			 * cap the swarm waits for room. */
			if (w->timer == 0) {
				for (int n = 0; n < 4 && room > 0; n++) {
					if (w->count-- > 0) {
						int x, y;
						switch (corner & 3) {
						case 0:  x = left;  y = bottom; break;
						case 1:  x = right; y = bottom; break;
						case 2:  x = right; y = top;    break;
						default: x = left;  y = top;    break;
						}
						x += rnd_signed(F(5));
						y += rnd_signed(F(5));
						if (w->type == EN_BLACKHOLE) {
							/* Room to grow: 20 units in from the walls. */
							x = clampi(x, F(20), ARENA_WF - F(21));
							y = clampi(y, F(20), ARENA_HF - F(21));
						}
						spawn_capped(w->type, x, y, id);
					}
					corner++;
				}
			}
			if (++w->timer > 10)
				w->timer = 0;
		}

		if (w->count <= 0 && !enemies_wave_alive(id))
			w->kind = WAVE_UNUSED;
	}
}

void spawner_update(void)
{
	if (spawner_index() < MAX_SPAWN_INDEX) {
		index16 = imin(MAX_SPAWN_INDEX << 16, index16 + 52);   /* +.0008 */
		if (spawner_index() > last_index)
			last_index = spawner_index();
	}

	int player_active = player.state == ST_RUNNING;
	if (player.state == ST_INACTIVE)
		wait_timer = 50;
	if (wait_timer > 0)
		wait_timer--;
	if (!player_active)
		wave_timer = 0;

	if (wait_timer > 0 || !player_active || bomb_active()) {
		check_timer = 0;
		return;
	}

	room = ENEMY_CAP - enemies_live_total();

	int index = spawner_index();
	if (++check_timer > 100 || index > 10) {
		check_timer = 0;
		if (index <= 1)
			spawn_some(EN_WANDERER, 2);
		else if (index < 3)
			spawn_some(EN_WANDERER, 4);
		spawn_some(EN_GRUNT, index <= 1 ? 2 : 4);
		if (index >= 1) {
			spawn_some(EN_SPINNER, 2);
			spawn_some(EN_WEAVER, 2);
		}
		if (index >= 2 && (rnd() % 100) < 4)
			spawn_some(EN_BLACKHOLE, 1);
	}

	int allowed = 0;
	if (index > 1)  allowed = 1;
	if (index > 12) allowed = 2;
	if (index > 20) allowed = MAX_WAVES;

	if (++wave_timer >= 20 && waves_running() < allowed) {
		wave_timer = 0;
		switch (rnd() % 13) {
		case 0:  new_wave(WAVE_SWARM, EN_GRUNT,   wave_size(20, PC_GRUNTS, 1));   break;
		case 1:  new_wave(WAVE_SWARM, EN_WEAVER,  wave_size(20, PC_WEAVERS, 1));  break;
		case 2:
			if (index > 4)
				new_wave(WAVE_SWARM, EN_SNAKE, wave_size(8, PC_SNAKES, 1));
			break;
		case 3:  new_wave(WAVE_SWARM, EN_SPINNER, wave_size(20, PC_SPINNERS, 1)); break;
		case 4:
			if (index > 4)
				new_wave(WAVE_SWARM, EN_BLACKHOLE, imax(4, holes_wanted()));
			break;
		case 5:
			if (index > 8)
				new_wave(WAVE_SWARM, EN_MAYFLY, wave_size(50, PC_MAYFLIES, 1));
			break;
		case 6:  new_wave(WAVE_RUSH, EN_GRUNT,    wave_size(20, PC_GRUNTS, 2));   break;
		case 7:  new_wave(WAVE_RUSH, EN_WEAVER,   wave_size(20, PC_WEAVERS, 2));  break;
		case 8:
			if (index > 4)
				new_wave(WAVE_RUSH, EN_SNAKE, wave_size(8, PC_SNAKES, 2));
			break;
		case 9:  new_wave(WAVE_RUSH, EN_SPINNER,  wave_size(20, PC_SPINNERS, 2)); break;
		case 11:
			/* ceil(rand * 4 * progress) / 2: often 0 or 1. */
			if (index > 4)
				new_wave(WAVE_RUSH, EN_REPULSOR, repulsors_wanted());
			break;
		default: break;   /* 10: the PC has black hole rushes commented out */
		}
	}

	run_waves();
}
