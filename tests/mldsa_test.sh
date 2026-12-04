#!/bin/sh
# Project: OS-001
# Date: 2026-12-04
# Authors: kwan, oda, sokpheng001
#
# Builds lib/mldsa.c for the host and runs tests/mldsa_test.c: exhaustive checks of the
# rounding functions against FIPS 204's algorithms, the hint property, NTT round trips and
# multiplication, then the NTT compared with a Python implementation of Algorithm 41.

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/mldsa_test.c lib/mldsa.c -o "$OUT/mldsa_test"

"$OUT/mldsa_test"

"$OUT/mldsa_test" gen > "$OUT/mldsa_test.out"
$PYTHON - "$OUT/mldsa_test.out" <<'PY'
import sys

q = 8380417

def bitrev8(m):
    return int(format(m, "08b")[::-1], 2)

def ntt(w):  # Algorithm 41
    w, m, length = list(w), 0, 128
    while length >= 1:
        for start in range(0, 256, 2 * length):
            m += 1
            z = pow(1753, bitrev8(m), q)
            for j in range(start, start + length):
                t = z * w[j + length] % q
                w[j + length] = (w[j] - t) % q
                w[j] = (w[j] + t) % q
        length //= 2
    return w

want = ntt([(i * i * 7919 + 13) % q for i in range(256)])
got = [int(v) for v in open(sys.argv[1]).read().split()[1:]]
if got != want:
    print("mldsa_test: the NTT differs from the Python implementation of FIPS 204")
    sys.exit(1)
print("mldsa_test: the NTT matches the Python implementation of FIPS 204")
PY
