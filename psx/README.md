# OpenGW for PlayStation: test build

This is a proof of concept, not the game yet. It answers one question before
the real port starts: can the PS1 run OpenGW's warping grid, the player ship,
bullets and particles at 60fps?

It contains:

- **Grid:** the spring grid from `grid.cpp`, using the same constants. Only the
  34×23 points the PC version actually draws are simulated (the PC simulates
  all 133×89), in fixed point, on the main thread.
- **Ship:** the player ship model from `entityPlayer1.cpp`, with two streams
  of bullets.
- **Bomb:** a shockwave through the grid.
- **Particles:** wall sparks, exhaust and bomb bursts, up to 384 at once (the
  PC uses 3000).
- **Glow:** the GPU's additive blending, with the grid optionally drawn twice.
  This replaces the PC's CPU blur.
- **Performance readout:** CPU, grid and whole-frame time as a percentage of
  one 60Hz frame.

## Controls

| Input | Action |
|---|---|
| Left stick / D-pad | Move |
| Right stick / △ ○ ✕ □ | Fire (△ up, ✕ down, □ left, ○ right; press two for diagonals) |
| R1 | Bomb |
| L1 | Grid passes per frame: 1 → 2 → 3 → 4 |
| SELECT | Grid glow on/off |
| START | Performance readout on/off |

The sticks only work with a DualShock in analog mode (red LED).

## Building

You need [PSn00bSDK](https://github.com/Lameguy64/PSn00bSDK) v0.24 or later,
CMake 3.21+ and Ninja.

```bash
export PSN00BSDK_LIBS=/path/to/psn00bsdk/lib/libpsn00b
export PSN00BSDK_TARGET=mipsel-none-elf   # or mipsel-linux-gnu, see below
cmake --preset default
cmake --build build
```

This produces `build/opengw.exe` (load it with an emulator or a serial
loader) and `build/opengw.bin` + `build/opengw.cue` (a bootable CD image).

### Using Ubuntu/Debian's `gcc-mipsel-linux-gnu`

The `mipsel-linux-gnu` cross compiler from apt works, with two caveats:

- PSn00bSDK's bundled C++ example doesn't compile with it, because it picks up
  Linux headers. This test is plain C, so it's unaffected.
- The linker adds a `GNU_STACK` program header that PSn00bSDK's `elf2x`
  (as of commit `5d9aa2d`) treats as code at address 0, producing a 2 GB EXE.
  Patch `tools/util/elf2x.c` to skip program headers whose type isn't
  `PT_LOAD`, or use the recommended `mipsel-none-elf` toolchain.

## Automated test in PCSX-Redux

`tools/autotest.lua` plays a scripted sequence of digital-pad input (moving,
firing, bombs, 4 grid passes), saves screenshots and quits.

You need PCSX-Redux's free OpenBIOS instead of a Sony BIOS. It's built from
the PCSX-Redux source tree (`src/mips/openbios`, run `make`; with Ubuntu's
cross compiler add `PREFIX=mipsel-linux-gnu FORMAT=elf32-tradlittlemips`).

```bash
mkdir -p shots
OPENGW_SHOTS=shots pcsx-redux -no-ui -run -fastboot -interpreter -softgpu -gpudrawtiming \
  -bios /path/to/openbios.bin -loadexe build/opengw.exe -dofile tools/autotest.lua
python3 tools/raw2png.py shots
```

Add `-callgrind profile.out` to profile the CPU, then summarise it with
`python3 tools/profile_summary.py build/opengw.elf profile.out`.

## Results so far (PCSX-Redux, NTSC, glow on)

| Scene | CPU per frame | FPS |
|---|---|---|
| Idle, 2 grid passes | ~63% | 60 |
| Moving and firing, 2 passes | ~72% | 60 |
| Bomb shockwave + 280 particles, 2 passes | ~76–85% | 60 |
| Firing point-blank into a wall, 2 passes | ~69% average | 44–60 (spikes) |
| 4 grid passes + firing | ~131% | 30 |

Where the time goes at 2 passes: grid physics ~35%, building the draw list
~30%, everything else under 10%.

Two passes is the right default. On the PC's fine grid a ripple moves one
point (1 unit) per pass, so 4 passes move it 4 units a frame; on this coarse
grid one pass already moves it 4 units.

What made it fast enough (it started at 20fps):

1. **Polylines for the grid.** Each grid row and column is one GPU polyline
   packet instead of a primitive per segment. Drawing went from ~78
   instructions per segment to a few per point.
2. **Cheaper spring maths.** Velocity is stored pre-multiplied by the time
   step, and the two remaining constants are applied as shifts. The R3000's
   multiply is slow, and GCC expands constant multiplies into long chains.

## How to read the numbers

Emulators don't time the CPU exactly (memory and cache stalls in particular).
Real hardware is usually slower than the emulator says. Treat emulator figures
as a lower bound, and confirm on a real console before tuning enemy and
particle counts.
