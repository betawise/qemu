#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure startup wall time and fixed-work Lua CPU time in fresh processes."""

import argparse
from pathlib import Path
from statistics import median
import subprocess
import time


def measure(binary, mode):
    script = Path(__file__).with_name("cost.lua").resolve()
    start = time.perf_counter()
    output = subprocess.check_output([binary, script, mode], text=True,
                                     timeout=30)
    wall = time.perf_counter() - start
    if mode == "startup":
        return wall
    label, seconds, count = output.split()
    if label != mode or int(count) < 0:
        raise ValueError(output)
    return float(seconds)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runners", type=Path, nargs="+")
    parser.add_argument("--trials", type=int, default=5)
    args = parser.parse_args()
    if args.trials < 1:
        parser.error("expected at least one trial")
    for mode in ("startup", "restore", "plain", "stack", "miss", "read",
                 "write", "execute"):
        samples = {binary: [] for binary in args.runners}
        for trial in range(args.trials):
            offset = trial % len(args.runners)
            for binary in args.runners[offset:] + args.runners[:offset]:
                samples[binary].append(measure(binary, mode))
        for binary, times in samples.items():
            print(mode, binary.name, f"{1000 * median(times):.3f} ms",
                  flush=True)


if __name__ == "__main__":
    main()
