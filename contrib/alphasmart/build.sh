#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build a committed prototype in fresh, disk-backed scratch.
set -euo pipefail
source_root=$(cd "$(dirname "$0")/../.." && pwd)
native=$(realpath "${1:?native source directory}")
out=$(realpath "${2:?fresh benchmark directory}")
cd "$out"
export TMPDIR="$out"
mkdir qemu
git -C "$source_root" archive HEAD | tar xf - -C qemu
cd qemu
for name in keycodemapdb berkeley-softfloat-3 berkeley-testfloat-3; do
    revision=$(sed -n 's/^revision = //p' "subprojects/$name.wrap")
    mkdir "subprojects/$name"
    curl -fsSL "https://codeload.github.com/qemu/$name/tar.gz/$revision" |
        tar -xz --strip-components=1 -C "subprojects/$name"
    if test -d "subprojects/packagefiles/$name"; then
        cp -r "subprojects/packagefiles/$name/." "subprojects/$name/"
    fi
done
export PIP_FIND_LINKS="$out/wheels"
python3 -m pip download --no-cache-dir --only-binary=:all: --no-deps \
    -d "$PIP_FIND_LINKS" setuptools==80.9.0 wheel==0.45.1 packaging==25.0
./configure --target-list=m68k-softmmu --with-devices-m68k=alphasmart \
    --without-default-devices --without-default-features --enable-tcg \
    --python="${QEMU_PYTHON:-python3}" --disable-werror --disable-docs \
    --disable-download --disable-tools --disable-plugins --disable-debug-info \
    --extra-cflags=-O2
bash contrib/alphasmart/board.sh "$native" build
make -C build -j1 JOBS=1 qemu-system-m68k
