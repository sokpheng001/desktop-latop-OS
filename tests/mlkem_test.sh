#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-04
# Authors: kwan, oda, sokpheng001
#
# Builds lib/mlkem.c and lib/mlkem1024.c with lib/sha3.c for the host and runs
# tests/mlkem_test.c: exhaustive and algebraic checks, ML-KEM-1024 against NIST's test
# vectors (tests/vectors/mlkem1024.txt), then sampling and NTT outputs compared with a
# second implementation of FIPS 203's Algorithms 7, 8 and 9 in Python (hashlib's SHAKE).

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/mlkem_test.c lib/mlkem.c lib/mlkem1024.c lib/sha3.c -o "$OUT/mlkem_test"

"$OUT/mlkem_test" tests/vectors/mlkem1024.txt

"$OUT/mlkem_test" gen > "$OUT/mlkem_test.out"
$PYTHON - "$OUT/mlkem_test.out" <<'PY'
import hashlib, sys

q = 3329

def bitrev7(i):
    return int(format(i, "07b")[::-1], 2)

def sample_ntt(seed):  # Algorithm 7
    stream = hashlib.shake_128(seed).digest(3 * 1024)
    a, pos = [], 0
    while len(a) < 256:
        c0, c1, c2 = stream[pos:pos + 3]
        pos += 3
        d1 = c0 + 256 * (c1 % 16)
        d2 = c1 // 16 + 16 * c2
        if d1 < q:
            a.append(d1)
        if d2 < q and len(a) < 256:
            a.append(d2)
    return a

def bits(data):
    return [(byte >> k) & 1 for byte in data for k in range(8)]

def cbd(data, eta):  # Algorithm 8
    b = bits(data)
    return [(sum(b[2 * i * eta + j] for j in range(eta))
             - sum(b[2 * i * eta + eta + j] for j in range(eta))) % q for i in range(256)]

def ntt(f):  # Algorithm 9
    f, i, length = list(f), 1, 128
    while length >= 2:
        for start in range(0, 256, 2 * length):
            zeta = pow(17, bitrev7(i), q)
            i += 1
            for j in range(start, start + length):
                t = zeta * f[j + length] % q
                f[j + length] = (f[j] - t) % q
                f[j] = (f[j] + t) % q
        length //= 2
    return f

rho = bytes((i * 5 + 3) % 256 for i in range(32))
s = bytes((200 - i) % 256 for i in range(32))
want = {
    "ntt00": sample_ntt(rho + bytes([0, 0])),
    "ntt31": sample_ntt(rho + bytes([3, 1])),
    "cbd2": cbd(hashlib.shake_256(s + bytes([6])).digest(128), 2),
    "cbd3": cbd(hashlib.shake_256(s + bytes([7])).digest(192), 3),
    "ntt": ntt([(i * i + 7) % q for i in range(256)]),
}
got = {}
for line in open(sys.argv[1]):
    name, *values = line.split()
    got[name] = [int(v) for v in values]
bad = [k for k in want if got.get(k) != want[k]]
if bad:
    print("mlkem_test: differs from the Python implementation of FIPS 203: %s" % bad)
    sys.exit(1)
print("mlkem_test: %d outputs match the Python implementation of FIPS 203" % len(want))
PY
