/*
 * Particles (particle.cpp). The PC pool is 3000; here it's 512 with shorter
 * lifetimes.
 * Licence: GPL-3.0, same as OpenGW.
 */
#include "game.h"

#define MAX_PARTICLES 512
#define PARTICLE_DRAG 3768   /* 0.92 */

typedef struct {
	int      x, y, vx, vy;
	int16_t  life, max_life;
	uint32_t rgb;
} Particle;

static Particle particles[MAX_PARTICLES];
static int      particle_next;
int             particles_alive;

void particles_clear(void)
{
	for (int i = 0; i < MAX_PARTICLES; i++)
		particles[i].life = 0;
}

void emit(int x, int y, int dx, int dy, int spread, int speed_min, int speed_rnd,
          int count, int life, uint32_t rgb)
{
	for (int i = 0; i < count; i++) {
		Particle *p = &particles[particle_next];
		particle_next = (particle_next + 1) & (MAX_PARTICLES - 1);

		int ux, uy;
		if (dx == 0 && dy == 0) {
			int a = rnd() & 4095;
			ux = icos(a);
			uy = isin(a);
		} else {
			int j = spread ? rnd_signed(spread) : 0;
			ux = dx + ((-dy * j) >> FX);
			uy = dy + (( dx * j) >> FX);
		}
		int s = speed_min + rnd_fixed(speed_rnd);
		p->x  = x;
		p->y  = y;
		p->vx = (ux * s) >> FX;
		p->vy = (uy * s) >> FX;
		p->life = p->max_life = life + rnd_fixed(life / 2 + 1);
		p->rgb = rgb;
	}
}

void particles_update(void)
{
	particles_alive = 0;
	for (int i = 0; i < MAX_PARTICLES; i++) {
		Particle *p = &particles[i];
		if (p->life <= 0)
			continue;
		p->life--;
		particles_alive++;

		p->vx = (p->vx * PARTICLE_DRAG) >> FX;
		p->vy = (p->vy * PARTICLE_DRAG) >> FX;
		p->x += p->vx;
		p->y += p->vy;

		if (p->x < 0)        { p->x = 0;        p->vx = -p->vx; }
		if (p->x > ARENA_WF) { p->x = ARENA_WF; p->vx = -p->vx; }
		if (p->y < 0)        { p->y = 0;        p->vy = -p->vy; }
		if (p->y > ARENA_HF) { p->y = ARENA_HF; p->vy = -p->vy; }
	}
}

void particles_draw(void)
{
	for (int i = 0; i < MAX_PARTICLES; i++) {
		const Particle *p = &particles[i];
		if (p->life <= 0)
			continue;
		int k  = (p->life << 8) / p->max_life;
		int x0 = to_sx(p->x), y0 = to_sy(p->y);
		int x1 = to_sx(p->x - p->vx * 3), y1 = to_sy(p->y - p->vy * 3);
		if (x0 == x1 && y0 == y1)
			x1++;
		gfx_line(Z_PARTICLES, x0, y0, x1, y1, rgb_scale(p->rgb, k));
	}
}
