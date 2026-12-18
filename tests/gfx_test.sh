#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-18
# Authors: kwan, oda, sokpheng001
#
# Builds the 2D drawing library (lib/gfx.c, lib/gfx_text.c) for the host and runs
# tests/gfx_test.c, with the address and undefined-behaviour checkers where the host
# compiler has them.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
if ! echo 'int main(void){return 0;}' | $HOSTCC $SAN -x c - -o "$OUT/san_probe" 2>/dev/null; then
    SAN=
fi

$HOSTCC -std=c17 -O1 -g -Wall -Wextra -Werror $SAN -Iinclude \
    tests/gfx_test.c lib/gfx.c lib/gfx_text.c lib/font.c -o "$OUT/gfx_test"

"$OUT/gfx_test"
