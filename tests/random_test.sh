#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-04
# Authors: kwan, oda, sokpheng001
#
# Builds kernel/random.c with lib/sha3.c for the host and runs tests/random_test.c: the
# generator's rules, then its outputs for fixed inputs recomputed from the construction
# described in kernel/random.c with Python's hashlib (an independent SHAKE256).

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/random_test.c kernel/random.c lib/sha3.c -o "$OUT/random_test"

"$OUT/random_test"

"$OUT/random_test" gen > "$OUT/random_test.out"
$PYTHON - "$OUT/random_test.out" <<'PY'
import hashlib, sys

key = bytes(32)
counter = 0

def add(data):
    global key
    key = hashlib.shake_256(b"Wyrm OS random add" + key + len(data).to_bytes(8, "little")
                            + data).digest(32)

def out(n):
    global key, counter
    s = hashlib.shake_256(b"Wyrm OS random out" + key + counter.to_bytes(8, "little")).digest(32 + n)
    counter += 1
    key = s[:32]
    return s[32:]

inp = bytes((i * 3 + 1) % 256 for i in range(40))
want = ["out0 " + out(16).hex()]
add(inp)
want.append("out1 " + out(100).hex())
add(inp[:7])
out(0)
want.append("out3 " + out(33).hex())
got = open(sys.argv[1]).read().split("\n")[:-1]
if got != want:
    print("random_test: output differs from the construction in kernel/random.c")
    print("  got:  %s\n  want: %s" % (got, want))
    sys.exit(1)
print("random_test: %d outputs match the construction (hashlib)" % len(want))
PY
