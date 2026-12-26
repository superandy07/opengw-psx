# OpenGW for PlayStation

A work-in-progress port of OpenGW to the original PlayStation, written in C
against [PSn00bSDK](https://github.com/Lameguy64/PSn00bSDK).

It plays: the warping grid, the player ship, all ten enemy types, the
original spawner, bombs, scoring, lives and game over, with a title screen
and high scores saved to a memory card.

![Title screen](shots/title.png) ![High scores](shots/high_scores.png)

![Contact sheet](shots/contact_sheet.png)

## What's ported

| Part | Status |
|---|---|
| Spring grid | Ported. Only the 34×23 points the PC version draws are simulated, in fixed point |
| Player ship, bombs | Ported |
| Grunt, wanderer, weaver, spinner, tiny spinner, mayfly | Ported, models and behaviour from the PC sources |
| Snake | Ported. The 23-segment tail follows a history of the head's positions; the tail is deadly to touch and soaks up bullets |
| Black hole | Ported. Shoot it once to wake it; then it pulls in enemies, particles, the grid, the ship and passing bullets, and grows as it feeds. Shoot it down for its points, or it bursts into protons |
| Repulsor | Ported: aims, charges and rethinks; its shield deflects bullets aimed at its face |
| Proton | Ported (octagons rather than 16-sided circles) |
| Spawner | Ported: difficulty curve, random spawns, swarm and rush waves for every type |
| Scoring | Multiplier every 25 kills (up to ×6), extra life every 75,000, extra bomb every 100,000 |
| Explosions and particles | Line fragments for enemies; up to 512 particles (the PC uses 3000) |
| Weapons | All three patterns. Every 10,000 points the weapon may change: the first change is always to pattern 2, then pattern 2 or 3 at random. You keep it when you lose a life; a new game starts on pattern 1 |
| Sound effects | Ported: 29 effects on the SPU, as on the PC (see below) |
| Music | Ported: the PC's two loops as CD audio tracks |
| Attract mode, high scores | Ported, with a demo and memory card saves (see below) |

Glow comes from the GPU's additive blending in place of the PC's CPU blur.

## Controls

| Input | Action |
|---|---|
| Left stick / D-pad | Move |
| Right stick / △ ○ ✕ □ | Fire (△ up, ✕ down, □ left, ○ right; press two for diagonals) |
| R1 or L1 | Bomb |
| START | Start, pause |
| SELECT | Performance readout on/off; while paused, quit to game over |

The sticks need a DualShock (or DuckStation's Analog Controller) in analog
mode. Those start in digital mode, so the game switches them to analog
itself, with the pad's config commands, and locks the ANALOG button. That
needs its own controller driver: the game reads the pad straight from the
serial port once a frame, because the BIOS pad driver can't send config
commands. On a digital-only pad, a line at the bottom of the screen says to
fire with the face buttons.

### Title screen and high scores

Left alone, the game goes round its attract mode: the title (12 seconds),
the high score table (8) and a demo that plays itself without sound effects
(30, or until the ship dies). START begins a game from any of them. The title
music is the PC's menu track.

A top-ten score asks for three initials, with the PC game's characters: up
and down change the letter, left and right move, ✕ goes on to the next and
START finishes. Games where a debug key changed the play (invincible, harder,
spawn, next weapon) don't count.

Scores are saved on the memory card in slot 1, in one block:

- They load when the game starts, and again on each round of the attract mode
  if there was no card or no save, so a card can go in later.
- Before each save the game reads the card's own table and merges the new
  scores into it, so swapping cards never wipes a table.
- If there is no card, it's full or it isn't formatted, the game says so and
  △ tries again. It never formats a card.
- The block holds two copies of the table, each with a checksum, and every
  write is read back and compared. If the card comes out in the middle of a
  save, one copy is still whole.

The game drives the card straight over the controller port (`memcard.c`),
because the BIOS card driver needs an interrupt that the game's own pad
reading turns off.

### Weapons

The three firing patterns from the PC game (`player.cpp`, `firePattern1-3`):

| Pattern | Volley | Rate | Missile speed |
|---|---|---|---|
| 1 | Two parallel streams | every 6 frames | 0.7 units a frame |
| 2 | A pair angled out ±0.8 rad, then one shot straight ahead | pair and single every 5 frames | 1.2 |
| 3 | Five-way spread | every 7 frames | 0.9 |

Pattern 3 keeps about 100 missiles in the air, so the bullet pool went up
from 96 to 128. Faster missiles push the grid harder, as on the PC, and
each pattern has its own looping shot sound.

### Views

L2 + □ steps through three views: tilted 3D (the default), top-down 3D and
flat.

**Tilted 3D** takes its look from the VR training missions in Metal Gear
Solid: solid shapes standing on a glowing grid floor, lit from within, with
bright edges.

- The camera leans back 40 degrees from straight down, 1.3 times closer than
  the flat view, so the far side of the arena is at the top of the screen.
  Everything goes through the GTE (the PS1's geometry coprocessor).
- Each enemy's line model is raised into a solid about 1.5 times its scale
  tall. Every edge becomes a translucent wall, bright along the top and
  fading to the floor, a dim cap fans in to the centre, and the edges are
  drawn over it as lines: full colour along the top, dimmer at the base and
  up the corners. The ship is the same without a cap (its outline is
  concave), and snake tails are low solids. Black holes and the ship's shield
  are spheres, so their outlines are round from any angle.
  Spawn ghosts, fragments, bullets and particles stay as lines.
- Everything is blended additively, so faces need no depth sorting.
- The grid is the floor the shapes stand on, with a flat line at the arena's
  edge.
- **Light pulses:** each 16 units the ship moves, a faint ring of light leaves
  from under it and runs out along the grid lines, fading out by 26 units.
  The grid points the ring passes over light up and the GPU's gouraud
  shading carries the light along the lines between them.
- Shapes are projected in eighths of a world pixel, which keeps small ones
  in shape.
- While the game sheds load, the solids drop their caps, uprights and far
  sides, and the near sides get brighter, so they still look solid.

**Top-down 3D:** ships, enemies, bullets, particles and point popups stay on
the play plane, exactly where they are in the flat view, and the shapes are
solids seen from above. The grid is a floor 160 units below them, in
perspective: it shows at two-thirds size and scrolls more slowly than the
play plane, which gives a sense of depth. The border line is on the play
plane, where the ship stops.

**Flat** is the original 2D view.

The settings are `GRID_DEPTH_3D` in game.h, `VIEW_DIST` and `TILT_*` in
gfx.c, and `PULSE_*` in grid.c.

Debug keys (hold L2):

| Input | Action |
|---|---|
| L2 + R2 | Invincible on/off |
| L2 + △ | Spawn index +4 (harder enemies, bigger waves) |
| L2 + ○ | Spawn a snake, a black hole and a repulsor near the ship |
| L2 + SELECT | Grid glow on/off |
| L2 + L1 | Grid passes per frame, 1 → 4 |
| L2 + □ | View: tilted 3D (at start) → top-down 3D → flat |
| L2 + ✕ | Next weapon pattern (1 → 2 → 3) |

## Source layout

| File | Contents |
|---|---|
| `main.c` | Main loop, game modes, HUD, performance readout |
| `game.h` | Shared types, fixed-point helpers (20.12), constants |
| `fixed.c` | Random numbers, sine/cosine, vector helpers |
| `gfx.c` | Double-buffered draw lists, lines, polylines, text |
| `grid.c` | The spring grid and its attractors (pushes, shockwave rings) |
| `particles.c` | Particle pool |
| `input.c` | Pad reading, and the port it shares with the memory card |
| `player.c` | Ship, bullets, bombs, death, respawn, scoring |
| `enemies.c` | Enemy models and behaviour, collisions, explosion fragments |
| `spawner.c` | The original spawner and its waves |
| `title.c` | Title screen, logo, score table, demo, entering initials |
| `scores.c` | The high score table, and merging it with the card's |
| `memcard.c` | Memory card protocol and the save file |
| `font_table.h` | The PC game's line font, made by `tools/make_font.py` |
| `sound.c` | Sound effects on the SPU: upload, voices, loops |
| `sfx.bin`, `sfx_table.h` | The sound bank and its table, made by `tools/make_sfx.py` |

## Sound

`tools/make_sfx.py` turns the PC game's WAV effects (`../sounds`, 44.1 kHz
16-bit) into one bank in the SPU's own format, ADPCM at 4 bits a sample:

| | Rate | Bitrate | Used for |
|---|---|---|---|
| Short, bright sounds | 22,050 Hz | about 100 kbit/s | shots, hits, enemy spawns, pickups |
| Long rumbles and loops | 11,025 Hz | about 50 kbit/s | bomb, deaths, black hole explosion, hum |

That is in line with what PS1 games used for effects. The whole bank is
288 KB, in the 508 KB of SPU RAM free after the reserved area (the same
sounds as 16-bit PCM would be 1,002 KB). Decoded back, the effects measure
19–49 dB signal-to-noise against the resampled originals, normal for SPU
ADPCM.

The bank is linked into the EXE (`sfx_data.s`) and copied into SPU RAM once
at startup, so nothing streams from the CD and the CPU does no mixing: it
only writes a few SPU registers when a sound starts or stops. Six voices
hold the loops (fire, thrust, background noise, mayfly buzz, black hole hum
that speeds up as the hole grows, repulsor charge); the other 18 play
one-shots, panned by where the sound happened relative to the ship. A bomb
can kill dozens of enemies in one frame, so the same sound won't restart
within 3 frames or take more than 3 voices.

### Music

The two music loops are too big for SPU RAM (71 MB between them), so they
go on the disc as CD audio tracks. The WAVs are already CD audio's own
format, 44.1 kHz 16-bit stereo (1,411 kbit/s), so they go on unchanged:

| Track | File | Length | Plays |
|---|---|---|---|
| 2 | `musicloop.wav` | 4:15 | in game |
| 3 | `menumusicloop.wav` | 2:27 | at game over, as on the PC |

The drive plays them by itself and the SPU mixes them with the effects, so
music uses no CPU time or RAM. `music.c` sets auto-pause, so the drive
stops at the end of a track and raises an interrupt; the main loop then
starts the track again.

The loop starts exactly where the music does. The drive's track list gives
start times to the second only, and each audio track has a 2-second silent
gap in front of it, so playing from that time could begin up to a second
into the gap. At startup the game seeks to it once per track and reads the
position from the disc's subcode, which inside the gap counts down to the
first sector of music. In PCSX-Redux this finds the same sectors as the cue
sheet, and a restart takes about one frame. On a real console the seek back
to the start of the track takes a little longer. Music sits at about a fifth of full volume, the
PC's balance against the effects, and drops lower while paused.

Music needs the disc image (`opengw.bin` + `.cue`). Booted as a bare EXE
there is no disc, so the game runs silent of music, with effects only.

To rebuild the bank after changing a WAV or the list in the script (needs
Python 3, NumPy and ffmpeg):

```bash
python3 tools/make_sfx.py ../sounds .
```

## Building

You need PSn00bSDK v0.24 or later, CMake 3.21+ and Ninja.

```bash
export PSN00BSDK_LIBS=/path/to/psn00bsdk/lib/libpsn00b
export PSN00BSDK_TARGET=mipsel-none-elf   # or mipsel-linux-gnu, see below
cmake --preset default
cmake --build build
```

This produces `build/opengw.exe` (load it with an emulator or a serial
loader) and `build/opengw.bin` + `build/opengw.cue` (a bootable CD image).

### Using Ubuntu/Debian's `gcc-mipsel-linux-gnu`

The `mipsel-linux-gnu` cross compiler from apt works, with caveats:

- PSn00bSDK's bundled C++ example doesn't compile with it, because it picks up
  Linux headers. This port is plain C, so it's unaffected.
- The linker adds a `GNU_STACK` program header that PSn00bSDK's `elf2x`
  (as of commit `5d9aa2d`) treats as code at address 0, producing a 2 GB EXE.
  Patch `tools/util/elf2x.c` to skip program headers whose type isn't
  `PT_LOAD`, or use the recommended `mipsel-none-elf` toolchain.
- Its libgcc is built for MIPS32, so its 64-bit divide uses the `clz`
  instruction, which the PS1's R3000 doesn't have, and the game crashes. Don't
  divide 64-bit numbers. To check a build:
  `mipsel-linux-gnu-objdump -d build/opengw.elf | grep -c clz` should print 0.

## Automated test in PCSX-Redux

`tools/game_test.lua` plays the game with scripted pad input. It reads the
game's `perf_stats` block from emulator RAM, logs it every second, saves
screenshots and quits after 4,500 frames (75 seconds). The count starts once
it has pressed START on the title screen:

- **Frames 0–1500:** normal play, moving and firing, with two bombs. At
  frame 250 a debug key spawns a snake, a black hole and a repulsor.
- **Frames 1500–4500:** stress test. It turns on invincibility and raises the
  spawn index to about 21 (near the top of the difficulty curve), which keeps
  100–150 enemies on screen. Bombs every 10 seconds.

You need PCSX-Redux's free OpenBIOS instead of a Sony BIOS. It's built from
the PCSX-Redux source tree (`src/mips/openbios`, run `make`; with Ubuntu's
cross compiler add `PREFIX=mipsel-linux-gnu FORMAT=elf32-tradlittlemips`).

```bash
mkdir -p shots
OPENGW_STATS_ADDR=0x$(mipsel-none-elf-nm build/opengw.elf | awk '/ perf_stats$/{print $1}') \
OPENGW_SHOTS=shots pcsx-redux -no-ui -run -fastboot -interpreter -softgpu -gpudrawtiming \
  -bios /path/to/openbios.bin -loadexe build/opengw.exe -dofile tools/game_test.lua
python3 tools/raw2png.py shots
```

To log sound and music too, set `OPENGW_SOUND_ADDR` and `OPENGW_MUSIC_ADDR`
to the addresses of `sound_stats` and `music_stats` the same way. Music needs
the disc: boot `-iso build/opengw.cue` in place of `-loadexe build/opengw.exe`.

Add `-callgrind profile.out` to profile the CPU (or set `OPENGW_PROF=profile.out`
to profile only the stress phase), then summarise it with
`python3 tools/profile_summary.py build/opengw.elf profile.out`.

## Performance (PCSX-Redux, NTSC, glow on, 1 grid pass)

Percentages are of one 60Hz frame. Past 100% the game draws every second or
third frame and runs a game step for each one skipped, so it keeps its speed.

| Scene | Frame time | Game speed | Drawn frames a second |
|---|---|---|---|
| Normal play | 62–71% on average, 93% at most | 100% | 60 |
| Stress, up to 75 enemies | 144–150% on average, two or three game steps included | 97–98% on average, 77% at worst | 60 in about 25% of samples, 30 in most, 20 in a few |

One run with each of the three weapons, tilted view. Before frame skipping
the stress phase ran at about 52% speed: a frame just over budget has to wait
for the next refresh, which put the whole game in slow motion.

The stress phase forces the spawn index to 20+ with an invincible ship.
The spawner now holds back while 75 enemies are alive (`ENEMY_CAP` in
spawner.c; a PS1 limit the PC game doesn't have). Rush waves drop whatever
doesn't fit; corner swarms wait for room. Protons from a black hole burst
can still go past the cap. With the cap at 100 the stress phase averaged ~107%, and ~105% at 75 before the grid changes below. Before the cap, crowds reached 150–250 enemies
at ~135–145% of a frame (peak 279%). Before load shedding (below), the
whole stress phase averaged about 145%.

Rough budget: the grid costs about 23% of a frame (17% while shedding), the HUD, ship, bullets
and particles about 20%, and each enemy about 0.5%. Going from a cap of 100
to 75 saved only a few percent: past that, it's the fixed costs (the grid
spring simulation above all) and bomb and explosion spikes that run over.
Real hardware will be slower than these emulator figures.

What made it fast enough:

1. **Polylines for the grid.** Each grid row and column is one GPU polyline
   packet instead of a primitive per segment.
2. **Cheaper spring maths.** Velocity is stored pre-multiplied by the time
   step, and the remaining constants are applied as shifts. The R3000's
   multiply is slow, and GCC expands constant multiplies into long chains.
3. **One grid pass a frame.** On the PC's fine grid a ripple moves one point
   (1 unit) per pass, so its 4 passes move it 4 units a frame. On this coarse
   grid one pass already moves it 4 units.
4. **Only the visible part of the grid is projected and drawn,** and grid
   pushes use a constant worked out once per push, not a square root per
   point.
5. **Enemy separation checks each nearby pair once,** through an 8-unit
   bucket grid, with a cheap length estimate in place of a square root. This
   halved the enemy update time in crowds.
6. **Enemy models use one transform per enemy,** not a scale and rotation per
   vertex.
7. **Enemy models are drawn as polyline strips,** one GPU packet per
   unbroken run of edges instead of one line packet per edge.
8. **Particles and explosion fragments are kept packed,** so their loops
   only visit live ones instead of every pool slot. Separation reuses the
   list of enemies built for the bucket grid.
9. **Load shedding.** When the last frame ran long, the grid glow pass is
   skipped, explosions emit half as many particles, and enemies are pushed
   apart every other frame, twice as hard. Full quality comes back after
   a second with time to spare. The perf readout shows the glow as SHED
   while this is on. The grid also drops to a checkerboard step (below).
10. **Cheaper grid.** While shedding, the spring step only updates the
    points where x + y has the frame's parity, which halves its cost.
    Ripples travel about half as fast and fade more slowly then; a stiffer
    spring to make up for it goes unstable. Grid colours are refreshed
    for half the points each frame, all the time, since they change
    slowly. Together these took the grid from ~25% to ~17% of a
    stress-test frame.

11. **Frame skipping.** If frames still run over after load shedding, the
    game draws every second refresh (or third, at worst) and runs that many
    game steps for each drawn frame (`adapt_to_load` in gfx.c).
12. **Sharing work between steps.** While shedding load, black hole pull,
    missile ripples and weavers' dodging run every other step at twice the
    strength; only the grid in view moves; snake tails draw every other
    segment, twice as long; and there are half as many particles and
    fragments at most.
13. **No waiting on the controller.** The pad doesn't acknowledge its last
    byte, and waiting for that to time out took about 3% of every frame. The
    game now works out the length of the reply from its id byte.

## How to read the numbers

Emulators don't time the CPU exactly (memory and cache stalls in particular).
Real hardware is usually slower than the emulator says. Treat emulator figures
as a lower bound, and confirm on a real console before tuning enemy and
particle counts.

Licence: GPL-3.0, same as OpenGW.
