#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the native benchmarks and a second adapter for this Unicorn revision.
set -euo pipefail
native=$(realpath "${1:?native source directory}")
moira=$(realpath "${2:?directory containing Moira.cpp}")
unicorn=$(realpath "${3:?Unicorn checkout}")
out=$(realpath "${4:?fresh benchmark directory}")
cd "$out"
mkdir uc sdk sdk/lib
git -C "$unicorn" archive 7c5db94191defc1e04a4f66f4eb1220903cba837 |
    tar xf - -C uc
cp -r uc/include sdk/
cmake -S uc -B uc-build -DUNICORN_ARCH=m68k -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DUNICORN_BUILD_TESTS=OFF \
    -DBUILD_SHARED_LIBS=ON
make -C uc-build -j1 JOBS=1 unicorn
cp -L uc-build/libunicorn.so.2 sdk/lib/
options=()
targets=()
if [[ -n ${LUA_SOURCE:-} ]]; then
    options=(-DALPHA_LUA=ON -DLUA_SOURCE="$LUA_SOURCE")
    targets=(alpha-lua alpha-lua-unicorn instrumentation-test)
fi
cmake -S "$native" "${options[@]}" -B native -DMOIRA_SOURCE="$moira" \
    -DUNICORN_ROOT="$out/sdk" \
    -DALPHA_DESKTOP=OFF -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG"
make -C native -j1 JOBS=1 acceptance cpu-moira acceptance-unicorn cpu-unicorn \
    "${targets[@]}"

# This commit indexes m68k_cpus_type_infos with the public enum value.
# M68000 is 1 (m68020), while the actual m68000 initializer is at 0.
sed '/uc_ctl_set_cpu_model/s/UC_CPU_M68K_M68000/0/' \
    "$native/unicorn.cpp" > slot.cpp
grep -q 'uc_ctl_set_cpu_model(cpu, 0)' slot.cpp
c++ -std=c++20 -O2 -DNDEBUG -DALPHA_UNICORN -I"$native" -I"$native/board" \
    -Isdk/include -c slot.cpp -o slot.o
libraries=()
if [[ -n ${LUA_SOURCE:-} ]]; then
    libraries=(native/libunicorn-tcp.a native/libalpha_lua.a)
    targets=(alpha-lua)
fi
for name in acceptance cpu "${targets[@]}"; do
    c++ native/CMakeFiles/"$name"-unicorn.dir/*.o slot.o \
        "${libraries[@]}" native/libunicorn-board.a \
        sdk/lib/libunicorn.so.2 -Wl,-rpath,"$out/sdk/lib" -o native/"$name"-slot
done
