#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-18
# Authors: kwan, oda, sokpheng001
#
# Builds the screen back buffer (kernel/backbuf.c) with the text console, the pointer's
# arrow and the drawing library for the host and runs tests/backbuf_test.c, with the
# address and undefined-behaviour checkers where the host compiler has them.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
if ! echo 'int main(void){return 0;}' | $HOSTCC $SAN -x c - -o "$OUT/san_probe" 2>/dev/null; then
    SAN=
fi

$HOSTCC -std=c17 -O1 -g -Wall -Wextra -Werror -ffreestanding -fno-builtin $SAN \
    -Dmemset=lib_memset -Dmemcpy=lib_memcpy -Dstrlen=lib_strlen -Iinclude \
    tests/backbuf_test.c kernel/backbuf.c kernel/fbcon.c kernel/fb.c lib/gfx.c lib/font.c lib/cursor.c \
    lib/string.c -o "$OUT/backbuf_test"

"$OUT/backbuf_test"
