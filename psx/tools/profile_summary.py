#!/usr/bin/env python3
"""Summarise a PCSX-Redux -callgrind profile by function.

Usage: profile_summary.py <opengw.elf> <callgrind.out> [nm command]
"""
import bisect
import collections
import re
import subprocess
import sys


def main() -> None:
    elf, prof = sys.argv[1], sys.argv[2]
    nm = sys.argv[3] if len(sys.argv) > 3 else "mipsel-none-elf-nm"
    syms = []
    for line in subprocess.run([nm, "-n", elf], capture_output=True, text=True, check=True).stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "tT":
            syms.append((int(parts[0], 16), parts[2]))
    addrs = [a for a, _ in syms]

    totals = collections.Counter()
    total = 0
    skip = False
    with open(prof) as f:
        for line in f:
            line = line.strip()
            if line.startswith("calls="):
                skip = True  # the next line is the inclusive cost of the call
                continue
            if skip:
                skip = False
                continue
            m = re.match(r"^(0x[0-9a-f]+) (\d+)$", line)
            if not m:
                continue
            addr, count = int(m.group(1), 16), int(m.group(2))
            total += count
            if 0x80010000 <= addr < 0x80200000:
                i = bisect.bisect_right(addrs, addr) - 1
                totals[syms[i][1] if i >= 0 else "?"] += count
            else:
                totals["<bios/other>"] += count

    print(f"total instructions: {total}")
    for name, count in totals.most_common(20):
        print(f"{count / total * 100:5.1f}% {count:>11} {name}")


if __name__ == "__main__":
    main()
