#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-08
# Authors: kwan, oda, sokpheng001
#
# Builds the UEFI device path walk (boot/uefi/devpath.c) for the host and runs
# tests/devpath_test.c.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/devpath_test.c boot/uefi/devpath.c -o "$OUT/devpath_test"

"$OUT/devpath_test"
