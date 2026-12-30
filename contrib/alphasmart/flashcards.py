#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Rotate Lua runners within each BetaWise FlashCards font fixture."""

import argparse
import importlib.util
import os
from pathlib import Path
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("betawise", type=Path)
    parser.add_argument("runners", type=Path, nargs="+")
    args = parser.parse_args()
    runners = [runner.resolve() for runner in args.runners]
    if len(set(runners)) != len(runners):
        parser.error("specify each runner once")
    tests = args.betawise.resolve() / "tests"
    os.environ["EMU"] = "alphasmart-emu"
    os.environ["BETAWISE_EMULATOR"] = str(tests / "alphasmart-emu/run")
    sys.path.insert(0, str(tests / "flashcards"))
    path = tests / "flashcards/check-emu.py"
    spec = importlib.util.spec_from_file_location("flashcards_driver", path)
    driver = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(driver)
    run_session = driver.RunSession
    totals = dict.fromkeys(runners, 0.0)
    offset = 0

    def compare_sessions(folder, *inputs):
        nonlocal offset
        results = {}
        for runner in runners[offset:] + runners[:offset]:
            os.environ["ALPHA_LUA"] = str(runner)
            output = folder.with_name(folder.name + "-" + runner.name)
            output.mkdir()
            observed = run_session(output, *inputs)
            results[runner] = output, observed
            totals[runner] += observed[3]
            print("MEASURE", folder.name, runner.name, "stack", observed[0],
                  "cpu", round(observed[3], 3), flush=True)
        offset = (offset + 1) % len(runners)
        reference, expected = results[runners[0]]
        for runner in runners[1:]:
            output, observed = results[runner]
            # Stack is reported separately. Keep the driver's headroom
            # checks, exact file comparison and ordered redraw checks.
            driver.Compare(reference, output, expected, observed,
                           cross=True, checkStack=False)
            if expected[0] != observed[0]:
                print("STACK DIFFERENCE", output.name, expected[0], observed[0])
        return expected

    # Keep the driver's builds, private media, validation and cleanup.
    driver.RunSession = compare_sessions
    sys.argv = [str(path), "--engine", "coroutine",
                "--stack-mode", "continuous"]
    driver.Main()
    for runner, seconds in totals.items():
        print("CPU seconds", runner.name, round(seconds, 3))


if __name__ == "__main__":
    main()
