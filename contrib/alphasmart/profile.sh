#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Link a separate diagnostic binary from the private Linux Ninja build.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cd "${1:?path to QEMU build directory}"
mkdir profile
cp alpha-lua-qemu profile/
cc -O2 -fPIC -c "$here/stack-count.c" -o profile/count.o
wrapper=tb_invalidate_phys_range_fast
output="profile/qemu-system-m68k profile/count.o -Wl,--wrap=$wrapper"
ninja -t commands qemu-system-m68k | tail -1 |
    sed "s@ -o qemu-system-m68k @ -o $output @" > profile/link
grep -q -- '--wrap=tb_invalidate_phys_range_fast' profile/link
bash profile/link
