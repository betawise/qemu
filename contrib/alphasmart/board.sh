#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the board glue privately, leaving the native CPU adapters untouched.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
native=$(realpath "${1:?path to alphasmart-emu/native}")
out=$(realpath "${2:?QEMU build directory}")
mkdir -p "$out/alpha/board"
cd "$out/alpha"
cp "$native"/*.h \
    "$native"/{acceptance,cpu-test,emulator,manager,media,files}.cpp .
cp "$native"/board/*.h board/
# Use the existing opaque Machine::Engine declaration, without libunicorn.
sed -i 's/ALPHA_UNICORN/ALPHA_QEMU/g' machine.h cpu-test.cpp
# Load sessions into private storage, then let the active board view
# QEMU-owned RAM directly. A second startup detaches the previous view.
sed -i '
    s/Bytes ram = Bytes(0x80000);/Bytes initialRam = Bytes(0x80000);\
    std::span<uint8_t> ram = initialRam;/
    s/ram.resize(classic/ram = ram.first(classic/
    s/ram = storage->ram;/std::ranges::copy(storage->ram, ram.begin());/
' machine.h
sed -i 's/board.ram.resize(0x40000)/board.ram = board.ram.first(0x40000)/' \
    cpu-test.cpp
# The native tests normally run both boards in one process. Our QEMU
# memory map has one geometry per process, so dispatch them separately.
cat >>cpu-test.cpp <<'EOF'

void CheckBoard(bool classic)
{
    if (classic) {
        CheckInterrupt();
    } else {
        CheckNeoDisplay();
    }
}
EOF
sed -i '/^    unsigned rejected_commands/i\
    bool ArrayMode() const {\
        return view == Memory && !prefix && next == Collect && !bypass;\
    }' board/flash.h
flags=(-std=c++20 -O2 -DNDEBUG -fPIC -DALPHA_QEMU -I. -Iboard -I"$here")
c++ "${flags[@]}" -Dmain=acceptance_main -c acceptance.cpp
c++ "${flags[@]}" -Dmain=frames_main -c cpu-test.cpp
c++ "${flags[@]}" -c emulator.cpp manager.cpp media.cpp files.cpp \
    "$here/board.cpp"
ar rcs "$out/libalphaboard.a" acceptance.o cpu-test.o emulator.o \
    manager.o media.o files.o board.o
