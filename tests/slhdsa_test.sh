#!/bin/sh
# Project: OS-001
# Date: 2026-12-09
# Authors: kwan, oda, sokpheng001
#
# Builds the SLH-DSA building blocks (lib/slhdsa.c) for the host and runs
# tests/slhdsa_test.c: address layout, base_2b, chains and WOTS+ round trips; then its PRF,
# F, H, chain and WOTS+ outputs are compared with a Python implementation of the same
# FIPS 205 algorithms (sections 4.2, 5 and 11.1, hashlib's SHAKE-256).

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/slhdsa_test.c lib/slhdsa.c lib/sha3.c -o "$OUT/slhdsa_test"

"$OUT/slhdsa_test"

"$OUT/slhdsa_test" gen > "$OUT/slhdsa_test.out"
$PYTHON - "$OUT/slhdsa_test.out" <<'PY'
import hashlib, sys

n, lg_w, w = 32, 4, 16
len1 = 8 * n // lg_w
len2 = 3  # floor(log2(len1 * (w - 1)) / lg_w) + 1 = floor(9.9 / 4) + 1
WOTS_HASH, WOTS_PK, WOTS_PRF = 0, 1, 5

def fill(count, seed):  # as fill() in slhdsa_test.c
    return bytes((seed * 31 + i * 7 + (i >> 3)) % 256 for i in range(count))

def adrs(layer, tree, typ, words):
    return (layer.to_bytes(4, "big") + tree.to_bytes(12, "big") + typ.to_bytes(4, "big")
            + b"".join(x.to_bytes(4, "big") for x in words))

def shake(*parts):
    return hashlib.shake_256(b"".join(parts)).digest(n)

def prf(pk_seed, sk_seed, a):
    return shake(pk_seed, a, sk_seed)

def t(pk_seed, a, m):
    return shake(pk_seed, a, m)

def base_2b(x, b, out_len):  # Algorithm 4
    bits = int.from_bytes(x, "big")
    total = 8 * len(x)
    return [(bits >> (total - b * (i + 1))) & ((1 << b) - 1) for i in range(out_len)]

LAYER, TREE, KP = 3, 0x0102030405060708, 9

def chain(x, i, s, pk_seed, chain_no):  # Algorithm 5
    for j in range(i, i + s):
        x = t(pk_seed, adrs(LAYER, TREE, WOTS_HASH, [KP, chain_no, j]), x)
    return x

def wots_sk(i, sk_seed, pk_seed):
    return prf(pk_seed, sk_seed, adrs(LAYER, TREE, WOTS_PRF, [KP, i, 0]))

def digits(m):
    msg = base_2b(m, lg_w, len1)
    csum = sum(w - 1 - d for d in msg) << ((8 - (len2 * lg_w) % 8) % 8)
    return msg + base_2b(csum.to_bytes((len2 * lg_w + 7) // 8, "big"), lg_w, len2)

def wots_pkgen(sk_seed, pk_seed):  # Algorithm 6
    ends = b"".join(chain(wots_sk(i, sk_seed, pk_seed), 0, w - 1, pk_seed, i)
                    for i in range(len1 + len2))
    return t(pk_seed, adrs(LAYER, TREE, WOTS_PK, [KP, 0, 0]), ends)

def wots_sign(m, sk_seed, pk_seed):  # Algorithm 7
    return b"".join(chain(wots_sk(i, sk_seed, pk_seed), 0, d, pk_seed, i)
                    for i, d in enumerate(digits(m)))

sk_seed, pk_seed, m, two = fill(n, 3), fill(n, 4), fill(n, 5), fill(2 * n, 6)
a = adrs(LAYER, TREE, WOTS_HASH, [KP, 0, 0])
want = {
    "adrs": a,
    "prf": prf(pk_seed, sk_seed, a),
    "f": t(pk_seed, a, two[:n]),
    "h": t(pk_seed, a, two),
    "chain": chain(m, 4, 9, pk_seed, 2),
    "wotspk": wots_pkgen(sk_seed, pk_seed),
    "wotssig": wots_sign(m, sk_seed, pk_seed),
}
got = {}
for line in open(sys.argv[1]):
    name, value = line.split()
    got[name] = bytes.fromhex(value)
bad = [k for k in want if got.get(k) != want[k]]
if bad:
    print("slhdsa_test: differs from the Python implementation of FIPS 205: %s" % bad)
    sys.exit(1)
print("slhdsa_test: %d outputs match the Python implementation of FIPS 205" % len(want))
PY
