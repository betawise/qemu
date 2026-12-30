<!--
SPDX-License-Identifier: GPL-2.0-or-later
-->

# AlphaSmart headless experiment

This private branch builds a single-purpose system emulator for the
AS3000 and 4 MiB Neo. The default QEMU machine set is unchanged.
The machine uses the patched QEMU m68000 CPU, exception entry, STOP
and RTE. The existing AlphaSmart C++ board supplies the peripherals,
firmware and session loaders, and test workloads. No Moira or Unicorn
code executes inside QEMU.

## Reproduce

Use a Linux shell with GCC, C++20, CMake, Ninja, QEMU build dependencies,
Python with pip and venv, curl, Git and tar. The scripts download QEMU's
pinned subprojects and Python build dependencies. Run from the parent
of the three checkouts with this branch committed and checked out.
Use alphasmart-emu dfd938c, the pinned Moira a029fe0 core, and a Unicorn
checkout containing 7c5db941. Set MOIRA to the directory containing
Moira.cpp. Set AS3000 and NEO to private native media directories, each
including calculator.os3kapp. QEMU_PYTHON can select another interpreter.

```bash
(
    set -eu
    work=$(mktemp -d "$PWD/.research-work/alpha.XXXXXXXX")
    trap 'rm -rf -- "$work"' EXIT
    export TMPDIR="$work"
    tools="$PWD/qemu/contrib/alphasmart"
    native="$PWD/alphasmart-emu/native"
    bash "$tools/build.sh" "$native" "$work"
    for model in as3000 neo; do
        ALPHA_MODEL="$model" ALPHA_TEST=--selftest ALPHA_MODE=direct \
            "$work/qemu/build/qemu-system-m68k" -M alphasmart -nodefaults \
            -no-user-config -display none -accel tcg,thread=single
    done
    bash "$tools/peers.sh" "$native" "$MOIRA" "$PWD/unicorn" "$work"
    python3 -B "$tools/compare.py" --native "$work/native" \
        --qemu "$work/qemu/build/qemu-system-m68k" \
        --as3000 "$AS3000" --neo "$NEO" --profile --trials 7
)
```

The comparison runs the firmware-free checks for each schedule. AS3000
checks timer wakeup, STOP, SR restoration, TRAP and RTE. Neo checks both
LCD ports and verifies that two consecutive MOVE.B
instructions from (A1)+ to the Neo LCD send the two expected bytes
and advance A1 by exactly two. In the original patched CPU, an MMIO
retry advanced the register twice. Forcing single-instruction blocks
also fixed the display. The separate translator commit instead ends
the block at a MOVE with source writeback and a memory destination.

The build uses a private copy of the board headers. It selects the opaque
CPU interface and exposes the flash command state there. Rebuild the
archive and relink after changing the C++ adapter. The experiment depends
on QEMU's internal single-threaded TCG interfaces.

## What is measured

Moira creates a temporary editor session for each model. Each runner
starts a fresh process and reads the same input. The boot workload
includes the battery and restart questions, entering A, saving, reopening
and entering B. Compare seven AS3000 or six Neo stable displays byte for
byte. A separate replay compares the initial editor and all 30 successive
frames including the cursor. The timed replay boots the saved editor,
types C twice per second, checks the document and end marker before
each key and at completion, and runs to 30 simulated seconds including
idle time. Fixture preparation and the 31-frame replay are untimed.
The runner rotates the order and reports median wall and child CPU time.
Failed engines are excluded and make the comparison exit unsuccessfully.

Unicorn uses its default batch of 128 estimated clocks. At 7c5db941,
the public M68000 enum has value 1, which indexes the m68020 initializer.
The extra slot runner changes only the model argument in a disposable
adapter to select the m68000 initializer at index 0.

## Scheduling experiments

Use `--engines moira unicorn slot copy shared block inline event direct`
to run the cumulative steps. Append a batch size as in `direct-43`.
The previous `qemu-256` spelling selects `copy`. All stages default to
256. Pass `-icount shift=0` only for copy and shared in standalone runs.
The runner supplies these options automatically.

| Stage | Change from preceding row |
| --- | --- |
| copy | Original instruction budgeting, copying RAM after each run |
| shared | Give the active C++ board a span over QEMU-owned RAM |
| block | Replace icount with a translated block clock, still exiting per budget |
| inline | Advance the board inside the block hook at budget boundaries |
| event | Poll on register writes and PLL reads without unconditional CPU exits |
| direct | Service synchronous MMIO inside the original block, avoiding replay |

The first two stages charge 12 clocks per guest instruction. Subsequent
stages keep the equivalent polling threshold (batch times 12 clocks) and
estimate each block at three clocks per code byte plus four, as in the
native Unicorn adapter. The hook accounts for jumps between linked
blocks. When QEMU retries an I/O instruction, discount the unused suffix
and allow the retry to finish before taking an interrupt. STOP advances
to board events. Inline polling returns control for deadlines, changes
to the interrupt pins, and failures. The direct mode requires the private
synchronous board with a single CPU and no icount or record/replay.

`--profile` prints counters for the untimed checks. Slices are calls to
the execution adapter. The block, retry and poll counters apply only to
the four block-based stages. Copied bytes count RAM synchronization at
run boundaries. Cycle estimates cover active time only.

## Limits

The machine uses a subclass of the standard m68000 CPU. During flash
commands its TLB refill sends operand accesses to a private MMIO alias
above the guest address space. Instruction fetches still see the array.
On return to array mode the machine refreshes the cached flash copy.

The C++ harness runs on the sole vCPU thread. Only the most recently
started machine can run. Starting another machine snapshots the old RAM
view before reusing the mapping. A session restarts from RAM and flash,
with no live CPU snapshot. Neither timing model is cycle accurate.
Use Moira for cycle-sensitive work. This test covers selected firmware
paths and does not validate flash programming, general device behavior,
USB, desktop integration, migration or arbitrary QEMU run controls.

## Local measurements

Seven rotating trials per configuration on an i3-1005G1 with -O2.
Cells show median wall / CPU milliseconds, including process startup.
The original row is a separate build of 18d50b4b83. Supply that binary
with `--original PATH` to include it alongside the in-build copy control.
All configurations passed 13 boot and 62 editor frames and both document
checks. Small differences between medians can reflect host variation.

| Engine | AS3000 boot | AS3000 editor | Neo boot | Neo editor |
| --- | ---: | ---: | ---: | ---: |
| moira | 275.8 / 275.5 | 133.5 / 133.0 | 741.2 / 740.5 | 366.1 / 365.8 |
| unicorn | 120.4 / 120.2 | 65.4 / 65.0 | 301.2 / 300.8 | 161.7 / 161.0 |
| slot | 122.5 / 122.1 | 65.7 / 65.4 | 300.0 / 299.5 | 164.2 / 163.9 |
| original | 217.8 / 217.6 | 105.5 / 105.2 | 715.3 / 715.1 | 371.0 / 370.7 |
| copy | 218.8 / 218.6 | 105.2 / 104.9 | 722.2 / 721.8 | 373.6 / 373.6 |
| shared | 209.3 / 208.7 | 103.6 / 103.3 | 694.8 / 694.1 | 382.2 / 382.2 |
| block | 221.8 / 221.6 | 101.1 / 100.9 | 680.3 / 679.8 | 354.0 / 353.8 |
| inline | 215.9 / 215.5 | 99.9 / 99.4 | 666.6 / 665.8 | 340.5 / 340.3 |
| event | 208.1 / 207.7 | 92.0 / 91.9 | 581.5 / 581.1 | 291.9 / 291.7 |
| direct | 137.0 / 136.8 | 67.5 / 67.2 | 363.4 / 363.0 | 178.0 / 177.4 |

Sharing RAM removed about 239 MiB and 605 MiB of copying on AS3000
and Neo boot respectively. It saved about 4% on boot and had little
consistent effect on editing. Switching clocks slowed AS3000 boot by
6% and reduced Neo editing by 7%. Inline advancement saved 1–4%.
Deferring exits saved 4–14%. Neo editing went from 297,997 adapter
calls to 803 between inline and event, with identical estimated clocks
and interrupt counts.

The largest gain came from servicing MMIO in place. The event runner
retried 364,643 and 1,291,202 instructions on AS3000 and Neo boot,
and 106,193 and 646,382 on their editor runs. Direct mode eliminated
those retries and cut wall time by 27–39% relative to event mode. This
also changes block boundaries and the timing estimate. All modes retain
QEMU's standard locking. These workloads do not isolate core throughput.

### Timing cross-check

During untimed 30-second replays, count hardware interrupt entries
in QEMU, calls to Machine::readIrqVector in a disposable Moira build
and irqs with UNICORN_STATS=1 in both native Unicorn runners.

| Editor | Moira | Both Unicorn selections | copy | direct |
| --- | ---: | ---: | ---: | ---: |
| AS3000 | 309 | 313 | 301 | 314 |
| Neo | 391 | 391 | 382 | 391 |

The interrupt discrepancy on AS3000 remains despite exact frame and
document matches. A three-trial sweep using the following arguments
passed all workload checks. AS3000 interrupt counts varied from 313 to
317. The largest interval offered little improvement over 256.

```sh
--engines direct-11 direct-43 direct-256 direct-1024 --profile --trials 3
```
