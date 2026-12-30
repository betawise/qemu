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


STAGES = ("copy", "shared", "block", "inline", "event", "direct")
NATIVE = ("moira", "unicorn", "slot")


def schedule(engine):
    name, _, quantum = engine.partition("-")
    if name == "qemu" or engine == "original":
        name = "copy"
    if not quantum:
        quantum = "256"
    if name not in STAGES or not quantum.isdecimal():
        raise ValueError(f"unknown schedule {engine}")
    if not 1 <= int(quantum) <= 1024:
        raise ValueError("batch must be in 1..1024")
    return name, quantum


def child_cpu():
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime + usage.ru_stime


def run(args, work, model, roms, engine, test, profile=False):
    environment = os.environ.copy()
    session = work / "fixture/editor"
    if engine not in NATIVE:
        stage, quantum = schedule(engine)
        environment.pop("ALPHA_STATS", None)
        if profile:
            print(model, engine, test, flush=True)
            environment["ALPHA_STATS"] = "1"
        environment.update(ALPHA_MODEL=model, ALPHA_ROMS=str(roms),
                           ALPHA_SESSION=str(session), ALPHA_TEST=test,
                           ALPHA_MODE=stage, ALPHA_QUANTUM=quantum)
        binary = args.original if engine == "original" else args.qemu
        command = [binary, "-M", "alphasmart", "-nodefaults",
                   "-no-user-config", "-display", "none",
                   "-accel", "tcg,thread=single"]
        if stage in ("copy", "shared"):
            command.extend(["-icount", "shift=0"])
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
            # The legacy binary only has the Neo writeback probe.
            legacy = engine == "original" and model == "as3000"
            if engine not in NATIVE and not legacy:
                run(args, work, model, roms, engine, "--selftest")
            for test in ("--boot-frames", "--frames", "--benchmark"):
                profile = args.profile and engine not in NATIVE
                data, _ = run(args, work, model, roms, engine, test, profile)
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
    parser.add_argument("--original", type=Path,
                        help="also benchmark the 18d50b4b83 executable")
    parser.add_argument("--profile", action="store_true",
                        help="print board counters during validation")
    parser.add_argument("--engines", nargs="+")
    parser.add_argument("--trials", type=int, default=5)
    args = parser.parse_args()
    if args.original:
        args.original = args.original.resolve()
    if not args.engines:
        args.engines = list(NATIVE)
        if args.original:
            args.engines.append("original")
        args.engines.extend(STAGES)
    if "original" in args.engines and not args.original:
        parser.error("original requires --original PATH")
    if args.trials < 1:
        parser.error("--trials must be positive")
    if len(set(args.engines)) != len(args.engines):
        parser.error("duplicate engine")
    for engine in args.engines:
        if engine not in NATIVE:
            try:
                schedule(engine)
            except ValueError as error:
                parser.error(str(error))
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
