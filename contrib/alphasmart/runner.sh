#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Preserve the caller's working directory and each argument, including spaces.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
export ALPHA_MODE=direct ALPHA_MODEL=neo ALPHA_TEST=--lua
if [[ ${0##*/} == acceptance-qemu ]]; then
    export ALPHA_MODEL=${1:?expected model} ALPHA_TEST=--native
else
    # Keep Lua frame sampling near the native JIT's 128-clock batch.
    export ALPHA_QUANTUM=${ALPHA_QUANTUM:-11}
fi
export ALPHA_ARGC=$#
index=0
for value; do
    export "ALPHA_ARG_$index=$value"
    index=$((index + 1))
done
exec "$here/qemu-system-m68k" -M alphasmart -nodefaults -no-user-config \
    -display none -accel tcg,thread=single
