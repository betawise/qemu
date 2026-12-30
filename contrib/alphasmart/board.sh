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
