#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-07
# Authors: kwan, oda, sokpheng001
#
# Builds ML-DSA-87 (lib/mldsa87.c with lib/mldsa.c and lib/sha3.c) for the host and runs
# tests/mldsa87_test.c against NIST's ACVP test vectors in tests/vectors/mldsa87.txt.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/mldsa87_test.c lib/mldsa87.c lib/mldsa.c lib/sha3.c -o "$OUT/mldsa87_test"

"$OUT/mldsa87_test" tests/vectors/mldsa87.txt
