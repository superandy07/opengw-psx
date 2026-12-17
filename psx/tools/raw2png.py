#!/usr/bin/env python3
"""Convert PCSX-Redux raw screenshots (from autotest.lua) to PNG.

Usage: raw2png.py <shots folder> [scale]
Needs Pillow.
"""
import sys
from pathlib import Path

from PIL import Image


def convert(raw: Path, scale: int) -> Path:
    w, h, bpp = (int(v) for v in raw.with_suffix(".txt").read_text().split())
    data = raw.read_bytes()
    if bpp == 24:
        img = Image.frombytes("RGB", (w, h), data[: w * h * 3])
    else:
        px = bytearray()
        for i in range(0, w * h * 2, 2):
            v = data[i] | (data[i + 1] << 8)
            r, g, b = v & 31, (v >> 5) & 31, (v >> 10) & 31
            px += bytes(((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2)))
        img = Image.frombytes("RGB", (w, h), bytes(px))
    if scale > 1:
        img = img.resize((w * scale, h * scale), Image.NEAREST)
    out = raw.with_suffix(".png")
    img.save(out)
    return out


def main() -> None:
    folder = Path(sys.argv[1])
    scale = int(sys.argv[2]) if len(sys.argv) > 2 else 2
    for raw in sorted(folder.glob("*.raw")):
        print(convert(raw, scale))


if __name__ == "__main__":
    main()
