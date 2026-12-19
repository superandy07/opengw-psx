#!/usr/bin/env python3
"""Convert OpenGW's WAV effects into a PS1 SPU sound bank.

Each effect is mixed to mono, resampled with ffmpeg's SoX resampler and
encoded as SPU ADPCM (16-byte blocks of 28 samples, about 3.5:1). The SPU
plays back at any rate up to 44.1 kHz, so each effect gets the lowest rate
that still sounds right: 22,050 Hz for short, bright sounds, 11,025 Hz for
long rumbles. Everything must fit in the SPU's 512 KB of sound RAM.

Writes psx/sfx.bin (the bank, uploaded to SPU RAM at startup) and
psx/sfx_table.h (offset, size, rate, loop and volume per effect).

usage: make_sfx.py <sounds dir> <psx dir>
"""
import subprocess
import sys
import numpy as np

# name, wav, rate (Hz), loop, volume (0..1, the PC game's mix levels)
SOUNDS = [
    ("FIRE",        "playerfire1",          22050, True,  0.55),
    ("FIRE2",       "playerfire2",          22050, True,  0.30),
    ("FIRE3",       "playerfire3",          22050, True,  0.50),
    ("THRUST",      "playerthrust",         11025, True,  0.20),
    ("SPAWN",       "playerspawn",          11025, False, 0.80),
    ("PLAYER_HIT",  "playerhit",            22050, False, 0.50),
    ("PLAYER_DEAD", "playerdead",           11025, False, 0.60),
    ("SHIELDS",     "sheildsdown",          22050, False, 0.60),
    ("EXTRA_LIFE",  "extralife",            11025, False, 0.40),
    ("EXTRA_BOMB",  "extrabomb",            22050, False, 0.40),
    ("BOMB",        "bomb",                 11025, False, 0.60),
    ("MULTIPLIER",  "multiplieradvance",    22050, False, 0.40),
    ("WALL_HIT",    "missilehitwall",       22050, False, 0.20),
    ("ENEMY_HIT",   "enemyhit",             22050, False, 0.45),
    ("SPAWN1",      "enemyspawn1",          22050, False, 0.40),
    ("SPAWN2",      "enemyspawn2",          22050, False, 0.40),
    ("SPAWN3",      "enemyspawn3",          22050, False, 0.40),
    ("SPAWN4",      "enemyspawn4",          22050, False, 0.40),
    ("SPAWN5",      "enemyspawn5",          22050, False, 0.30),
    ("SPAWN6",      "enemyspawn6",          11025, False, 0.30),
    ("WELL_HIT",    "gravitywellhit",       22050, False, 0.25),
    ("WELL_ALERT",  "gravitywellalert",     22050, False, 0.50),
    ("WELL_EXPLODE","gravitywellexplode",   11025, False, 0.60),
    ("WELL_DEAD",   "gravitywelldestroyed", 11025, False, 0.40),
    ("WELL_HUM",    "gravitywellhumloop",   11025, True,  0.30),
    ("REPULSOR",    "repulsor",             22050, True,  0.40),
    ("MAYFLIES",    "mayflies",             11025, True,  0.15),
    ("NOISE",       "backgroundnoiseloop",  11025, True,  0.20),
    ("MENU",        "menuselect",           22050, False, 0.30),
]

SPU_RAM_FREE = 512 * 1024 - 0x1010   # first 4 KB: capture buffers + dummy

FILTERS = [(0, 0), (60, 0), (115, -52), (98, -55), (122, -60)]


def load(path, rate):
    pcm = subprocess.run(
        ["ffmpeg", "-v", "error", "-i", path, "-ac", "1",
         "-af", "aresample=resampler=soxr:precision=28", "-ar", str(rate),
         "-f", "s16le", "-"],
        check=True, capture_output=True).stdout
    return np.frombuffer(pcm, dtype="<i2").astype(np.int32)


def encode_block(samples, hist, flags):
    """Encode 28 samples; try every filter and shift, keep the least error."""
    best = None
    for f, (k1, k2) in enumerate(FILTERS):
        # Predict with the ideal (unquantised) history to pick the shift.
        h1, h2 = hist
        peak = 0
        for s in samples:
            p = s - ((h1 * k1 + h2 * k2 + 32) >> 6)
            peak = max(peak, abs(p))
            h2, h1 = h1, s
        # The smallest right shift that holds the peak in 4 bits.
        r = 0
        while r < 12 and (peak >> r) > 7:
            r += 1
        for rr in (r, min(r + 1, 12)):
            shift = 12 - rr
            h1, h2 = hist
            nibbles, err = [], 0
            for s in samples:
                pred = (h1 * k1 + h2 * k2 + 32) >> 6
                n = (s - pred + (1 << (rr - 1) if rr else 0)) >> rr
                n = max(-8, min(7, n))
                d = ((n << 12) >> shift) + pred
                d = max(-32768, min(32767, d))
                err += (s - d) ** 2
                nibbles.append(n & 15)
                h2, h1 = h1, d
            if best is None or err < best[0]:
                best = (err, f, shift, nibbles, (h1, h2))
    _, f, shift, nib, hist = best
    out = bytes([shift | (f << 4), flags]) + bytes(
        nib[i] | (nib[i + 1] << 4) for i in range(0, 28, 2))
    return out, hist


def encode(pcm, loop):
    pcm = np.clip(pcm, -32768, 32767)
    n = (len(pcm) + 27) // 28 * 28
    pcm = np.concatenate([pcm, np.zeros(n - len(pcm), dtype=np.int32)])
    blocks = n // 28
    out, hist = bytearray(), (0, 0)
    for b in range(blocks):
        flags = 0
        if b == 0:
            flags |= 4                     # loop start
        if b == blocks - 1:
            flags |= 3 if loop else 1      # end: repeat, or stop and mute
        data, hist = encode_block([int(x) for x in pcm[b * 28:(b + 1) * 28]], hist, flags)
        out += data
    if not loop:
        # One silent block that loops on itself: stray voices go quiet.
        out[-15] &= ~3                     # last real block: no end flag
        out += bytes([0, 4 | 3]) + bytes(14)
    return bytes(out)


def main():
    sounds_dir, psx_dir = sys.argv[1], sys.argv[2]
    bank, rows, total_pcm = bytearray(), [], 0
    for name, wav, rate, loop, vol in SOUNDS:
        pcm = load(f"{sounds_dir}/{wav}.wav", rate)
        adpcm = encode(pcm, loop)
        while len(bank) % 64:
            bank += b"\0"                  # SPU DMA moves 64-byte blocks
        rows.append((name, len(bank), len(adpcm), rate, loop, vol, len(pcm)))
        bank += adpcm
        total_pcm += len(pcm) * 2
        print(f"{name:13s} {wav:22s} {rate:5d} Hz {len(pcm)/rate:5.2f} s "
              f"{len(adpcm)/1024:6.1f} KB  {len(adpcm)*8*rate/len(pcm)/1000:5.1f} kbit/s")
    while len(bank) % 64:
        bank += b"\0"
    print(f"bank {len(bank)/1024:.1f} KB of {SPU_RAM_FREE/1024:.1f} KB free SPU RAM "
          f"(16-bit PCM would be {total_pcm/1024:.0f} KB)")
    if len(bank) > SPU_RAM_FREE:
        sys.exit("bank does not fit in SPU RAM")

    with open(f"{psx_dir}/sfx.bin", "wb") as f:
        f.write(bank)
    with open(f"{psx_dir}/sfx_table.h", "w") as f:
        f.write("/* Generated by tools/make_sfx.py: do not edit. */\n")
        f.write("#ifndef SFX_IDS\n#define SFX_IDS\nenum {\n")
        for r in rows:
            f.write(f"\tSFX_{r[0]},\n")
        f.write("\tSFX_COUNT\n};\n#endif\n\n#if defined(SFX_TABLE) && !defined(SFX_TABLE_DONE)\n#define SFX_TABLE_DONE\n")
        f.write("/* offset, bytes, rate, loop, volume (0x3fff = full), frames */\n")
        f.write("static const SfxInfo sfx_info[SFX_COUNT] = {\n")
        for name, off, size, rate, loop, vol, n in rows:
            frames = (n * 60 + rate - 1) // rate + 1
            f.write(f"\t{{ 0x{off:05x}, {size:6d}, {rate}, {int(loop)}, "
                    f"0x{int(vol * 0x3fff):04x}, {frames:3d} }},  /* {name} */\n")
        f.write("};\n#endif\n")


if __name__ == "__main__":
    main()
