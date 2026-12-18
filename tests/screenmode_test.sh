#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-18
# Authors: kwan, oda, sokpheng001
#
# Builds the boot screen mode choice (boot/uefi/screenmode.c) for the host and runs
# tests/screenmode_test.c, with the address and undefined-behaviour checkers where the
# host compiler has them.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
if ! echo 'int main(void){return 0;}' | $HOSTCC $SAN -x c - -o "$OUT/san_probe" 2>/dev/null; then
    SAN=
fi

$HOSTCC -std=c17 -O1 -g -Wall -Wextra -Werror -ffreestanding -fno-builtin $SAN -Iinclude \
    tests/screenmode_test.c boot/uefi/screenmode.c -o "$OUT/screenmode_test"

"$OUT/screenmode_test"
