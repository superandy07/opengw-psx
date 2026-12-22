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

/* Live particles are kept packed at the front, so the loops never walk
 * empty slots. When the pool is full, new ones overwrite old ones in turn. */
static Particle particles[MAX_PARTICLES];
static int      particle_next;
int             particles_alive;

void particles_clear(void)
{
	particles_alive = 0;
}

void emit(int x, int y, int dx, int dy, int spread, int speed_min, int speed_rnd,
          int count, int life, uint32_t rgb)
{
	if (shed_load)
		count = (count + 1) >> 1;   /* frames running long: half as many */
	for (int i = 0; i < count; i++) {
		Particle *p;
		int most = shed_load ? MAX_PARTICLES / 2 : MAX_PARTICLES;
		if (particles_alive < most) {
			p = &particles[particles_alive++];
		} else {
			particle_next = (particle_next + 1) & (most - 1);
			p = &particles[particle_next];
		}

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

/* Active black holes pull particles in (attractor::evaluateParticle):
 * pull / 2 / d^2, curving by .25 rad, with d at least the attractor's
 * radius of 6. Inside the hole they fade fast (particle.cpp). */
static void hole_pull(Particle *p, const Hole *h, int pull)
{
	int dx6 = (h->x - p->x) >> 6, dy6 = (h->y - p->y) >> 6;
	if (iabs(dx6) > (40 << 6) || iabs(dy6) > (40 << 6))
		return;
	int d6 = approx_len(dx6, dy6);
	if (d6 < (h->r >> 6)) {
		p->life = (p->life * 7) >> 3;
		if (d6 == 0)
			return;
	}
	int dc = imax(d6, 6 << 6);
	int acc = (pull * 32) / ((dc * dc) >> 6);   /* pull * 2048 / dc^2 */
	int ax = (dx6 * acc) / d6, ay = (dy6 * acc) / d6;
	rotate2d(&ax, &ay, 3969, 1013);                  /* cos/sin(.25) */
	p->vx = clampi(p->vx + ax, -F(2), F(2));
	p->vy = clampi(p->vy + ay, -F(2), F(2));
}

void particles_update(void)
{
	for (int i = 0; i < particles_alive; ) {
		Particle *p = &particles[i];
		if (--p->life <= 0) {
			*p = particles[--particles_alive];   /* run the moved one next */
			continue;
		}

		/* While shedding load: every other step, twice as hard. */
		if (!shed_load || ((i ^ frame_count) & 1))
			for (int h = 0; h < num_holes; h++)
				hole_pull(p, &holes[h], holes[h].pull << shed_load);

		p->vx = (p->vx * PARTICLE_DRAG) >> FX;
		p->vy = (p->vy * PARTICLE_DRAG) >> FX;
		p->x += p->vx;
		p->y += p->vy;

		if (p->x < 0)        { p->x = 0;        p->vx = -p->vx; }
		if (p->x > ARENA_WF) { p->x = ARENA_WF; p->vx = -p->vx; }
		if (p->y < 0)        { p->y = 0;        p->vy = -p->vy; }
		if (p->y > ARENA_HF) { p->y = ARENA_HF; p->vy = -p->vy; }
		i++;
	}
}

void particles_draw(void)
{
	for (int i = 0; i < particles_alive; i++) {
		const Particle *p = &particles[i];
		if (p->life <= 0)
			continue;   /* a black hole can cut it to 0 */
		int k  = (p->life << 8) / p->max_life;
		int x0, y0;
		project(p->x, p->y, &x0, &y0);
		if ((unsigned) x0 >= SCREEN_W || (unsigned) y0 >= SCREEN_H)
			continue;
		int x1 = x0 - span_x(p->vx * 3), y1 = y0 - span_y(p->vy * 3);
		if (x0 == x1 && y0 == y1)
			x1++;
		gfx_line(Z_PARTICLES, x0, y0, x1, y1, rgb_scale(p->rgb, k));
	}
}
