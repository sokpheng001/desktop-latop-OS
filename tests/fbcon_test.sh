#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-01
# Authors: kwan, oda, sokpheng001
#
# Builds the font (lib/font.c) and the framebuffer text console (kernel/fbcon.c) for the
# host and runs tests/fbcon_test.c. The same program renders the reference screens the
# boot tests compare with. Our memset/memcpy/strlen are renamed so they do not collide
# with the host C library linked into the test.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
    -Dmemset=lib_memset -Dmemcpy=lib_memcpy -Dstrlen=lib_strlen \
    -Iinclude \
    tests/fbcon_test.c kernel/fbcon.c kernel/fb.c lib/font.c lib/string.c -o "$OUT/fbcon_test"

"$OUT/fbcon_test"
