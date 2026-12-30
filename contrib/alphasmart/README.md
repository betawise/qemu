<!--
SPDX-License-Identifier: GPL-2.0-or-later
-->

# AlphaSmart headless experiment

This private branch builds a single-purpose system emulator for the
AS3000 and Neo. The default QEMU machine set is unchanged.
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
Programming and erase update the executable mirror at chip completion.
Returning to array mode only changes the mapping.

The C++ harness runs on the sole vCPU thread. Only the most recently
started machine can run. Starting another machine snapshots the old RAM
view before reusing the mapping. A session restarts from RAM and flash,
with no live CPU snapshot. Neither timing model is cycle accurate.
Use Moira for cycle-sensitive work. The boot test covers selected firmware
paths. The separate Lua checks below cover programming and applet USB.
Desktop integration, migration and arbitrary run controls are untested.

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

## Optional Lua runner

Set `LUA_SOURCE` to an absolute Lua 5.4 source directory **before** both
build scripts. The comparison used MAME's `3rdparty/lua/src` and BetaWise
b07fb8a. No firmware is needed for these checks inside the subshell above.

```bash
build="$work/qemu/build"
lua="$build/alpha-lua-qemu"
"$lua" "$native/instrumentation.lua"
"$lua" "$tools/check.lua"
ctest --test-dir "$work/native" -R instrumentation --output-on-failure
python3 -B "$tools/bench.py" "$work/native/alpha-lua" \
    "$work/native/alpha-lua-slot" "$lua"
```

The wrapper accepts the normal script and arguments. Use trusted scripts
only. Each process runs one Lua interpreter on QEMU's sole vCPU thread.
The optional build compiles the native binding and loopback transport
against a private copy of the board headers. It reuses the opaque engine
interface that the native Unicorn runner uses. The shim depends on the
native source layout and the private m68k translator. No shared TCG
changes or desktop dependencies are required.

The Lua wrapper defaults to `ALPHA_QUANTUM=11` (132 estimated clocks).
At 256 the FlashCards boot sequence missed the Enter dispatch. The
non-Lua acceptance runner keeps the original 256. Neither the estimated
clock nor the order of overlapping interrupts is a hardware reference.

- PC stops occur before the listed instruction. Execution observers use
  the executing opcode address. Read taps see opcode execution and
  translated data reads, without prefetch or extension-word fetches.
- Data hooks cover translated integer operands. Longwords present two
  word callbacks. Host memory accesses bypass taps. Exception entry and
  transfers internal to CPU helpers bypass the translated operand hooks.
  A bus watch temporarily limits blocks to one instruction. A PC write
  from a data tap can take effect at the next block boundary.
- Late execution observers invalidate affected code. A new access class
  or a callback changing code can require a complete translation flush.
  Removing a tap disables its callback but can leave the hook installed.
  Probe registrations belong to the interpreter, across board resets.
- The wrapper supports AS3000, 2 MiB Neo and 4 MiB Neo media. A storage
  reload restores flash and RAM and restarts the CPU. It does not save
  a running CPU, devices or translated blocks.

### Private workload commands

Use a built BetaWise SDK, font providers and disposable test inputs.
Run these from the workspace with the same shell variables. Run one job
at a time. On workstations with a single-job policy also put a wrapper
on PATH appending `-j1 JOBS=1` to nested make commands. USB requires
loopback. The Manager check includes a disconnect, restart and readback.

```bash
(
    export EMU=alphasmart-emu FLASHCARDS_TEST_TMPDIR="$work"
    export BETAWISE_EMULATOR="$PWD/betawise/tests/alphasmart-emu/run"
    cd betawise
    for suffix in '' -slot -qemu; do
        bin="$work/native"
        if [[ $suffix == -qemu ]]; then bin="$build"; fi
        export ALPHA_LUA="$bin/alpha-lua$suffix"
        "$ALPHA_LUA" tests/lua/check.lua "$PWD/tests/lua"
        python3 -B tests/flashcards/check-emu.py --engine coroutine \
            --stack-mode continuous
        python3 -B tests/filemanager/archive/check-ui.py
        python3 -B "$native/check-usb.py" "$bin/acceptance$suffix" \
            as3000 "$AS3000"
        python3 -B "$native/check-usb.py" "$bin/acceptance$suffix" neo "$NEO"
        python3 -B tests/filemanager/check-usb-applet.py
        python3 -B tests/filemanager/check-usb-neo.py
        python3 -B tests/filemanager/check-usb-neo.py --neo1
    done
)
```

Run the following from the workspace for cross-core comparisons. This
uses BetaWise's existing fixture and verification functions, rotating
runner order within each font configuration. The driver compares files
and ordered redraw labels before the temporary directories close. It
reports stack differences independently and enforces the applet's
headroom limit on every run.

```bash
python3 -B "$tools/flashcards.py" "$PWD/betawise" \
    "$work/native/alpha-lua" "$work/native/alpha-lua-slot" "$lua"
```

### Instrumentation results

Linux x86-64, i3-1005G1, Lua 5.4.8, GCC with C++ at -O2. The Lua C
sources used -O2 in QEMU and CMake Release (-O3) in the native builds.
Unicorn here uses the actual m68000 slot at 7c5db941. The normal public
enum runner also passed the Lua smoke, FlashCards and archive UI tests.

Five rotating trials per row. Values are median milliseconds of process
CPU time except for startup, which measures process wall time including
exit. Restore is the average of ten reloads per trial, including file
reads. The synthetic loop runs 300,000 iterations of five instructions,
with a PC stop at the end. Each active tap must deliver exactly 300,000
callbacks. Moira uses the native read-tap fallback for execution.
The stack row enables monitoring with writes outside the stack range.

| Workload | Moira | Unicorn | QEMU |
| --- | ---: | ---: | ---: |
| Empty script startup | 7.57 | 6.08 | 27.44 |
| Restore 4 MiB flash and 512 KiB RAM | 6.07 | 6.83 | 6.98 |
| Loop without extra probes | 66.58 | 17.08 | 5.09 |
| Stack monitor | 71.69 | 44.52 | 9.47 |
| Unmatched write tap | 68.24 | 43.76 | 9.06 |
| Read callback | 109.69 | 116.49 | 43.11 |
| Write callback | 106.40 | 120.74 | 45.06 |
| Execution callback | 112.64 | 38.82 | 34.36 |

All three engines passed 75 boot and editor frame checks and both
30-key document replays. Both Manager transfers on each engine read
back exactly 1,286 characters after restart. Combined AS3000 and Neo
Manager wall times were 30.57, 29.49 and 28.34 seconds respectively
for Moira, Unicorn and QEMU. The paced USB connection limits throughput.

All three matched 301 FlashCards LCD and text files and 117 ordered
redraw labels. Moira and QEMU used 5,606 stack bytes with every font.
Both Unicorn selections reported 5,608 with Small and 5,606 otherwise.
All ten File Manager archive UI cases passed. Backup and browse peaks
were 5,708 and 3,352 on AS3000. Neo backup reached 5,724 on all three.
Neo browse reached 4,668 on Moira and 4,656 on both JITs. These are
observations under different instruction and interrupt schedules. No
hardware measurement establishes which peak to expect.

All nine applet USB cases per engine passed, covering writable MTP
and writable and read-only PTP on AS3000 and both Neo generations.
The timings below are CPU seconds. FlashCards sums the five rotated
sessions, including launch but excluding image assembly and validation.
Archive times sum runner processes for the ten recipes. USB times
include the whole driver, build and host. Host load and CPU frequency
varied. Multiple values are successive passes, not confidence intervals.

| Workload | Moira | Unicorn | QEMU |
| --- | ---: | ---: | ---: |
| Neo FlashCards | 20.62 | 19.22 | 6.39 |
| Archive UI, both models | 21.88 / 19.43 | 15.40 / 12.43 | 35.29 / 25.02 |
| AS3000 applet USB | 27.99 | 23.34 | 35.36 / 28.00 |
| Neo applet USB | 41.83 | 41.15 | 73.21 / 48.92 |
| Early Neo applet USB | 45.84 | 36.72 | 61.06 / 48.91 |

The tight loop and FlashCards favor QEMU. Neither predicts the archive
or USB result. Retain Moira for timing-sensitive checks. A full system
process and private translator changes add maintenance cost even when
the public Lua interface is unchanged.

## Archive and USB follow-up

The synthetic tap loop keeps data and code on different pages. File
Manager executes flash routines on the stack, then pushes ordinary data
onto the same page. As long as even one translated block remains there,
TCG checks each store for overlapping code. On Linux x86-64, samples
taken on the vCPU thread showed page lookup, locking, dirty checks and
translation invalidation in both archive and USB. No Lua data probes
ran during the measured Neo writable MTP case.

The old machine at 4614344787 copied 3,348,103,168 bytes across 1,549
returns to array mode in the ten archive recipes. With changed ranges,
Neo backup copied just 470 bytes, down from 1,031,798,784. The five Neo
recipes still needed 29,310,388 slow store checks. The last RAM page
alone accounted for 29,305,091. Count calls, not discarded translations.

Retire translations on the top RAM page once 64 consecutive blocks have
run elsewhere. The grace period lets short calls return without forcing
immediate recompilation. Every live translation retains normal TCG
coherence. This reduced top-page checks to 1,535. A disposable second
RAM mapping for instruction fetch with byte comparisons at block entry
took about the same CPU time (7.02 vs 6.95 user seconds for the five
Neo drivers). It would also change how writes within a block behave.
The retained approach uses one RAM image and no shared TCG changes.

Use the Lua-enabled build above. Run the flash test with the normal
runner. For a separate diagnostic runner, run the following once per
fresh build with GNU ld and Ninja. The wrapper counts RAM slow writes by
4 KiB page, assuming RAM is the first RAMBlock. Page 7f is the top Neo
page. The wrapper works with the earlier machine too. The counters
printed by ALPHA_STATS in the updated machine include flash bytes and
stack evictions. Use the normal runner without counters for timing.

```bash
build="$work/qemu/build"
"$build/alpha-lua-qemu" "$tools/flash.lua"
bash "$tools/profile.sh" "$build"
export ALPHA_LUA="$build/profile/alpha-lua-qemu" ALPHA_STATS=1
export BETAWISE_EMULATOR="$PWD/betawise/tests/alphasmart-emu/run"
(cd betawise && python3 -B tests/filemanager/archive/check-ui.py --model neo)
```

Using the same board sources and pinned Unicorn slot as above, the
ten archive sessions took the following process CPU seconds. Each
entry sums user and system time for five sessions, excluding fixture
generation. The new Unicorn runner uses the private MC68000 system
selector, direct SR reads and an array read mapping. The original
runner used the slot-zero workaround. All four runs passed.

| Archive | QEMU before | QEMU after | Unicorn before | Unicorn after |
| --- | ---: | ---: | ---: | ---: |
| AS3000 | 15.78 | 3.70 | 9.37 | 9.46 |
| Neo | 28.59 | 4.78 | 12.73 | 10.96 |
| Combined | 44.37 | 8.48 | 22.10 | 20.42 |

On the fixed-work microbenchmarks, checking for a requested exit only
after a potential bus callback reduced the stack and unmatched write
medians from 9.34 and 8.84 ms to 8.48 and 7.69 ms (three rotations).
This change cannot explain the USB result with no data probes.

The USB rows below include the Python driver and build overhead, using
the same three applet cases on each model. Values are user plus system
CPU seconds for a single pass. Host load varied substantially. Treat
the two Neo results as ties. All 18 tests passed, including the packet,
recovery and callback restoration checks.

| Applet USB | QEMU after | Unicorn after |
| --- | ---: | ---: |
| AS3000 | 13.68 | 24.89 |
| Neo | 15.09 | 15.45 |
| Early Neo | 15.41 | 15.32 |

An additional Neo writable MTP run (`check-usb-neo.py --case m-w`)
isolated costs using runner CPU seconds only. The original QEMU used
21.69 s, range updates alone 18.64 s and the final machine 4.47 s.
The last two copied zero changed flash bytes. Four stack evictions in
the last run relieved the repeated store checks. Guest work was similar
at 72 to 74 million blocks. Original Unicorn used 17.74 s. The CPU port
with guest frames and direct SR reads used 13.37 s. Adding direct flash
reads and range invalidation reduced this to 4.61 s. These are individual
runs. USB polling, interrupt schedules and host frequency vary.

For the new Unicorn runner see the private experiment/alphasmart branch
at a06d2dc0 in the Unicorn checkout. The changes are local to the two
experiments. No system libraries or desktop defaults are required.
