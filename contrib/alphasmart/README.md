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
    ALPHA_MODEL=neo ALPHA_TEST=--selftest \
        "$work/qemu/build/qemu-system-m68k" -M alphasmart -nodefaults \
        -no-user-config -display none -accel tcg,thread=single -icount shift=0
    bash "$tools/peers.sh" "$native" "$MOIRA" "$PWD/unicorn" "$work"
    python3 -B "$tools/compare.py" --native "$work/native" \
        --qemu "$work/qemu/build/qemu-system-m68k" \
        --as3000 "$AS3000" --neo "$NEO"
)
```

The self-test needs no ROM. It checks that two consecutive MOVE.B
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

## Limits

The machine uses a subclass of the standard m68000 CPU. During flash
commands its TLB refill sends operand accesses to a private MMIO alias
above the guest address space. Instruction fetches still see the array.
On return to array mode the machine refreshes the cached flash copy.

The C++ harness runs on the sole vCPU thread. QEMU maps RAM and flash
directly, routes other accesses through MMIO and copies RAM back when
the harness regains control. Only the most recently started machine
can run. A session restarts from RAM and flash, with no live CPU snapshot.
The board advances by 12 estimated clocks per retired instruction in
bounded batches (default 256), with early exits on register writes and PLL reads.
STOP advances to board events. Batch sizes are instruction counts,
unrelated to Unicorn's clock units. Neither timing model is cycle accurate.
Use Moira for cycle-sensitive work. This test covers selected firmware
paths and does not validate flash programming, general device behavior,
USB, desktop integration, migration or arbitrary QEMU run controls.

## Local measurements

Five rotating trials on an i3-1005G1, optimized builds with -O2.
Each cell gives median wall / CPU milliseconds. All five configurations
passed both models, including 13 boot and 62 replay frames per runner.
Wall time includes process startup and varies with host contention.

| Engine | AS3000 boot | AS3000 editor | Neo boot | Neo editor |
| --- | ---: | ---: | ---: | ---: |
| Moira | 272 / 272 | 135 / 134 | 1419 / 1233 | 426 / 424 |
| Unicorn public | 117 / 116 | 64 / 63 | 513 / 495 | 176 / 176 |
| Unicorn slot 0 | 117 / 117 | 64 / 63 | 575 / 491 | 302 / 281 |
| QEMU 32 | 309 / 308 | 229 / 229 | 1839 / 1609 | 856 / 806 |
| QEMU 256 | 233 / 232 | 174 / 173 | 1369 / 1258 | 695 / 678 |

Larger batches reduced QEMU time in all four workloads. QEMU 256 and
Moira were close on Neo boot, with their order reversed for CPU time.
Unicorn used less CPU in every workload. These are end-to-end results
for this adapter, including TCG entry, device callbacks, board scheduling
and RAM copies. They do not isolate raw instruction throughput.
