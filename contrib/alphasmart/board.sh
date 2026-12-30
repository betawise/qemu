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
    s/ram.resize(classic/ram = std::span(initialRam).first(classic/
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
        return view == Memory;\
    }' board/flash.h
# Keep the executable mirror coherent at the point each chip actually
# changes storage. The AS3000 completes its write in Advance(), while
# Neo completes in Write(). The device model owns sector geometry.
sed -i '
    /^namespace standalone/i\
extern "C" void alpha_changed(const uint8_t *, unsigned, unsigned);
    /image\[offset+1\] \&= data;/a\
            alpha_changed(image.data(), offset, 2);
    /std::fill_n(image.begin()/a\
            alpha_changed(image.data(), offset / bytes * bytes, bytes);
    /if(op == 0x10) std::fill(image.begin()/c\
            if(op == 0x10) {\
                std::fill(image.begin(), image.end(), 255);\
                alpha_changed(image.data(), 0, image.size());\
            }
' board/flash.h
sed -i '
    /^namespace standalone/i\
extern "C" void alpha_changed(const uint8_t *, unsigned, unsigned);
    /else flash\[address\] \&= data;/a\
        alpha_changed(flash.data(), address, length ? length : 1);
' as3000.h
test "$(grep -c 'alpha_changed(' board/flash.h)" = 4
test "$(grep -c 'alpha_changed(' as3000.h)" = 2
flags=(-std=c++20 -O2 -DNDEBUG -fPIC -DALPHA_QEMU -I. -Iboard -I"$here")
extra=()
if [[ -n ${LUA_SOURCE:-} ]]; then
    flags+=(-DALPHA_TCP -DALPHA_LUA)
    cp "$native"/{lua,socket}.cpp .
    sed -i 's/ALPHA_UNICORN/ALPHA_QEMU/g' instrumentation.h lua.cpp
    sed -i '
        /^static uint64_t nextPoll = 0;/d
        /^static int Load/i\static uint64_t nextPoll = 0;
        /Media media{/i\
    if(cpu.inTap) return luaL_error(L, "load during callback");\
    board = Board{};\
    cpu.exited = false;\
    nextPoll = 0;
        /Bytes bytes = board.ram;/c\
    Bytes bytes(board.ram.begin(), board.ram.end());
        /fresh.ram = std::move/i\
    fresh.initialRam = std::move(board.initialRam);
    ' lua.cpp
    mkdir -p lua54
    (
        cd lua54
        for file in "$LUA_SOURCE"/*.c; do
            case ${file##*/} in
                lua.c|luac.c|onelua.c) continue ;;
            esac
            cc -O2 -fPIC -DNDEBUG -c "$file"
        done
    )
    c++ "${flags[@]}" -I"$LUA_SOURCE" -Dmain=lua_main -c lua.cpp
    c++ "${flags[@]}" -c socket.cpp "$here/probes.cpp"
    extra=(lua.o socket.o probes.o lua54/*.o)
    for name in alpha-lua-qemu acceptance-qemu; do
        install -m 755 "$here/runner.sh" "$out/$name"
    done
fi
c++ "${flags[@]}" -Dmain=acceptance_main -c acceptance.cpp
c++ "${flags[@]}" -Dmain=frames_main -c cpu-test.cpp
c++ "${flags[@]}" -c emulator.cpp manager.cpp media.cpp files.cpp \
    "$here/board.cpp"
ar rcs "$out/alpha/new.a" acceptance.o cpu-test.o emulator.o \
    manager.o media.o files.o board.o "${extra[@]}"
mv "$out/alpha/new.a" "$out/libalphaboard.a"
