#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-18
# Authors: kwan, oda, sokpheng001
#
# Builds the window manager (kernel/wm.c) with the drawing library and font for the host
# and runs tests/wm_test.c, with the address and undefined-behaviour checkers where the
# host compiler has them.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
if ! echo 'int main(void){return 0;}' | $HOSTCC $SAN -x c - -o "$OUT/san_probe" 2>/dev/null; then
    SAN=
fi

$HOSTCC -std=c17 -O1 -g -Wall -Wextra -Werror -ffreestanding $SAN -Iinclude \
    tests/wm_test.c kernel/wm.c lib/gfx.c lib/gfx_text.c lib/font.c -o "$OUT/wm_test"

"$OUT/wm_test"
