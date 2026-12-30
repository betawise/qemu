#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare the headless AS3000 and Neo workloads using private ROMs."""

import argparse
import os
from pathlib import Path
import resource
from statistics import median
import subprocess
import tempfile
import time


def child_cpu():
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime + usage.ru_stime


def run(args, work, model, roms, engine, test):
    environment = os.environ.copy()
    session = work / "fixture/editor"
    if engine.startswith("qemu"):
        quantum = engine.split("-")[1]
        environment.update(ALPHA_MODEL=model, ALPHA_ROMS=str(roms),
                           ALPHA_SESSION=str(session), ALPHA_TEST=test,
                           ALPHA_QUANTUM=quantum)
        command = [args.qemu, "-M", "alphasmart", "-nodefaults",
                   "-no-user-config",
                   "-display", "none", "-accel", "tcg,thread=single",
                   "-icount", "shift=0"]
    else:
        environment["UNICORN_BATCH"] = "128"
        suffix = "" if engine == "moira" else "-" + engine
        if test == "--frames":
            command = [args.native / ("cpu-" + engine), model, roms, session]
        else:
            command = [args.native / ("acceptance" + suffix), model, roms, test]
            if test == "--benchmark":
                command.append(session)
    before = child_cpu()
    start = time.perf_counter()
    data = subprocess.check_output(command, cwd=work, env=environment,
                                   timeout=90)
    return data, (time.perf_counter() - start, child_cpu() - before)


def verify(model, test, data, reference):
    if test == "--benchmark":
        if data.strip() != b"Verified 30 keystrokes":
            raise ValueError("Missing document verification")
        return
    size = 264 * 65 if model == "neo" else 240 * 36
    count = 31 if test == "--frames" else (6 if model == "neo" else 7)
    if len(data) != size * count:
        raise ValueError(f"{test} received {len(data)} bytes, "
                         f"expected {size * count}")
    if data != reference:
        changed = []
        for index in range(count):
            area = slice(index * size, (index + 1) * size)
            if data[area] != reference[area]:
                changed.append(index)
        raise ValueError(f"{test} different frames {changed}")


def compare(args, work, model, roms):
    run(args, work, model, roms, "moira", "--mame-fixture")
    reference = {}
    for test in ("--boot-frames", "--frames"):
        data, _ = run(args, work, model, roms, "moira", test)
        verify(model, test, data, data)
        reference[test] = data

    eligible = []
    failed = False
    for engine in args.engines:
        try:
            for test in ("--boot-frames", "--frames", "--benchmark"):
                data, _ = run(args, work, model, roms, engine, test)
                verify(model, test, data, reference.get(test))
            print(model, engine, "passed boot, editor frames and document",
                  flush=True)
            eligible.append(engine)
        except (subprocess.SubprocessError, ValueError) as error:
            print(model, engine, "excluded", error, flush=True)
            failed = True

    for test in ("--boot-frames", "--benchmark"):
        samples = {engine: [] for engine in eligible}
        for trial in range(args.trials):
            offset = trial % len(eligible) if eligible else 0
            for engine in eligible[offset:] + eligible[:offset]:
                data, times = run(args, work, model, roms, engine, test)
                verify(model, test, data, reference.get(test))
                samples[engine].append(times)
        for engine, values in samples.items():
            wall, cpu = map(median, zip(*values))
            print(f"{model} {test} {engine}: {wall:.4f}s wall, {cpu:.4f}s CPU",
                  flush=True)
    return failed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("qemu", "native", "as3000", "neo"):
        parser.add_argument("--" + option, type=Path, required=True)
    engines = ["moira", "unicorn", "slot", "qemu-32", "qemu-256"]
    parser.add_argument("--engines", nargs="+", default=engines)
    parser.add_argument("--trials", type=int, default=5)
    args = parser.parse_args()
    if args.trials < 1:
        parser.error("--trials must be positive")
    for engine in args.engines:
        if engine in ("moira", "unicorn", "slot"):
            continue
        prefix, _, quantum = engine.partition("-")
        if prefix != "qemu" or not quantum.isdecimal():
            parser.error("expected moira, unicorn, slot or qemu-N")
        if not 1 <= int(quantum) <= 1024:
            parser.error("QEMU batch must be in 1..1024")
    args.native = args.native.resolve()
    args.qemu = args.qemu.resolve()
    failed = False
    for model in ("as3000", "neo"):
        with tempfile.TemporaryDirectory(prefix="alpha-") as directory:
            roms = getattr(args, model).resolve()
            failed |= compare(args, Path(directory), model, roms)
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
