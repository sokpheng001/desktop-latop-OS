#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-03
# Authors: kwan, oda, sokpheng001
#
# Builds lib/sha3.c for the host and runs tests/crypto_test.c: known answers, then the
# outputs for 401 message lengths (across every block boundary of each rate) compared
# byte for byte with Python's hashlib, an independent implementation.

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/crypto_test.c lib/sha3.c -o "$OUT/crypto_test"

"$OUT/crypto_test"

"$OUT/crypto_test" gen > "$OUT/crypto_test.out"
$PYTHON - "$OUT/crypto_test.out" <<'PY'
import hashlib, sys

want = []
for n in range(401):
    m = bytes((i * 7 + n) % 256 for i in range(n))
    want.append("sha3_256 %d %s" % (n, hashlib.sha3_256(m).hexdigest()))
    want.append("sha3_512 %d %s" % (n, hashlib.sha3_512(m).hexdigest()))
    want.append("shake128 %d %s" % (n, hashlib.shake_128(m).hexdigest(200)))
    want.append("shake256 %d %s" % (n, hashlib.shake_256(m).hexdigest(300)))
got = open(sys.argv[1]).read().split("\n")[:-1]
bad = [w.split()[:2] for w, g in zip(want, got) if w != g]
if bad or len(got) != len(want):
    print("crypto_test: %d of %d outputs differ from hashlib, first: %s"
          % (len(bad) + abs(len(got) - len(want)), len(want), bad[:1]))
    sys.exit(1)
print("crypto_test: %d outputs match hashlib" % len(want))
PY
