#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-09
# Authors: kwan, oda, sokpheng001
#
# Builds SLH-DSA-SHAKE-256s (lib/slhdsa.c) for the host and runs tests/slhdsa256s_test.c
# against NIST's ACVP test vectors in tests/vectors/slhdsa256s.txt.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/slhdsa256s_test.c lib/slhdsa.c lib/sha3.c -o "$OUT/slhdsa256s_test"

"$OUT/slhdsa256s_test" tests/vectors/slhdsa256s.txt
