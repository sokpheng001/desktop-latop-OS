#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-04
# Authors: kwan, oda, sokpheng001
#
# Builds lib/mldsa.c for the host and runs tests/mldsa_test.c: exhaustive checks of the
# rounding functions against FIPS 204's algorithms, the hint property, NTT round trips and
# multiplication, packing, then the NTT, sampling and packing compared with a Python
# implementation of the same FIPS 204 algorithms (hashlib's SHAKE).

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/mldsa_test.c lib/mldsa.c lib/sha3.c -o "$OUT/mldsa_test"

"$OUT/mldsa_test"

"$OUT/mldsa_test" gen > "$OUT/mldsa_test.out"
$PYTHON - "$OUT/mldsa_test.out" <<'PY'
import hashlib, sys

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

def rej_ntt_poly(seed):  # Algorithm 30 with 14
    x, a, pos = hashlib.shake_128(seed).digest(3 * 2000), [], 0
    while len(a) < 256:
        z = x[pos] + 256 * x[pos + 1] + 65536 * (x[pos + 2] & 127)
        pos += 3
        if z < q:
            a.append(z)
    return a

def half(b, eta):  # Algorithm 15
    if eta == 2 and b < 15:
        return (2 - b % 5) % q
    if eta == 4 and b < 9:
        return (4 - b) % q
    return None

def rej_bounded(seed, eta):  # Algorithm 31
    x, a, pos = hashlib.shake_256(seed).digest(2000), [], 0
    while len(a) < 256:
        z = x[pos]
        pos += 1
        z0, z1 = half(z % 16, eta), half(z // 16, eta)
        if z0 is not None:
            a.append(z0)
        if z1 is not None and len(a) < 256:
            a.append(z1)
    return a

def bits_le(data):
    return [(byte >> k) & 1 for byte in data for k in range(8)]

def bit_unpack(v, b, nbits):  # Algorithm 19
    bl = bits_le(v)
    return [(b - sum(bl[i * nbits + j] << j for j in range(nbits))) % q for i in range(256)]

def expand_mask(rho, index, g1bits):  # Algorithm 34 (one polynomial)
    c = g1bits + 1
    v = hashlib.shake_256(rho + index.to_bytes(2, "little")).digest(32 * c)
    return bit_unpack(v, 1 << g1bits, c)

def sample_in_ball(seed, tau):  # Algorithm 29
    x = hashlib.shake_256(seed).digest(8 + 4000)
    h = bits_le(x[:8])
    c, pos = [0] * 256, 8
    for i in range(256 - tau, 256):
        j = x[pos]
        pos += 1
        while j > i:
            j = x[pos]
            pos += 1
        c[i] = c[j]
        c[j] = q - 1 if h[i + tau - 256] else 1
    return c

def bit_pack(w, b, nbits):  # Algorithm 17
    bl = [((b - x) % q >> j) & 1 for x in w for j in range(nbits)]
    return [sum(bl[8 * k + t] << t for t in range(8)) for k in range(len(bl) // 8)]

rho = bytes((i * 13 + 5) % 256 for i in range(64))
want = {
    "ntt": ntt([(i * i * 7919 + 13) % q for i in range(256)]),
    "rejntt": rej_ntt_poly(rho[:32] + bytes([3, 6])),
    "bounded2": rej_bounded(rho + (9).to_bytes(2, "little"), 2),
    "bounded4": rej_bounded(rho + (300).to_bytes(2, "little"), 4),
    "mask19": expand_mask(rho, 7, 19),
    "mask17": expand_mask(rho, 1000, 17),
    "ball60": sample_in_ball(rho, 60),
    "ball39": sample_in_ball(rho[:32], 39),
}
want["pack"] = bit_pack(want["ball39"], 2, 3)
got = {}
for line in open(sys.argv[1]):
    name, *values = line.split()
    got[name] = [int(v) for v in values]
bad = [k for k in want if got.get(k) != want[k]]
if bad:
    print("mldsa_test: differs from the Python implementation of FIPS 204: %s" % bad)
    sys.exit(1)
print("mldsa_test: %d outputs match the Python implementation of FIPS 204" % len(want))
PY
