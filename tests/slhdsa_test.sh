#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-09
# Authors: kwan, oda, sokpheng001
#
# Builds the SLH-DSA building blocks (lib/slhdsa.c) for the host and runs
# tests/slhdsa_test.c: address layout, base_2b, chains, WOTS+ and hypertree round trips and
# rejections; then its PRF, F, H, chain, WOTS+, XMSS and hypertree outputs are compared
# with a Python implementation of the same FIPS 205 algorithms (sections 4.2, 5, 6, 7 and
# 11.1, hashlib's SHAKE-256): the Python side rebuilds the XMSS trees and verifies the C
# hypertree signature against the top root it computes itself.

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
hp, d, TREE_TYPE = 8, 8, 2

def chain(x, i, s, pk_seed, chain_no, layer=LAYER, tree=TREE, kp=KP):  # Algorithm 5
    for j in range(i, i + s):
        x = t(pk_seed, adrs(layer, tree, WOTS_HASH, [kp, chain_no, j]), x)
    return x

def wots_sk(i, sk_seed, pk_seed, layer=LAYER, tree=TREE, kp=KP):
    return prf(pk_seed, sk_seed, adrs(layer, tree, WOTS_PRF, [kp, i, 0]))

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

def leaf_pk(sk_seed, pk_seed, layer, tree, kp):  # Algorithm 6 for leaf kp
    ends = b"".join(chain(wots_sk(i, sk_seed, pk_seed, layer, tree, kp), 0, w - 1, pk_seed, i,
                          layer, tree, kp) for i in range(len1 + len2))
    return t(pk_seed, adrs(layer, tree, WOTS_PK, [kp, 0, 0]), ends)

def xmss_tree(sk_seed, pk_seed, layer, tree):  # every node of Algorithm 9, level by level
    levels = [[leaf_pk(sk_seed, pk_seed, layer, tree, i) for i in range(1 << hp)]]
    for z in range(1, hp + 1):
        below = levels[-1]
        levels.append([t(pk_seed, adrs(layer, tree, TREE_TYPE, [0, z, i]),
                         below[2 * i] + below[2 * i + 1]) for i in range(len(below) // 2)])
    return levels

def xmss_sign(levels, m, sk_seed, pk_seed, layer, tree, idx):  # Algorithm 10
    sig = b"".join(chain(wots_sk(i, sk_seed, pk_seed, layer, tree, idx), 0, dg, pk_seed, i,
                         layer, tree, idx) for i, dg in enumerate(digits(m)))
    return sig + b"".join(levels[j][(idx >> j) ^ 1] for j in range(hp))

def xmss_pk_from_sig(idx, sig, m, pk_seed, layer, tree):  # Algorithm 11
    dg = digits(m)
    ends = b"".join(chain(sig[i * n:(i + 1) * n], dg[i], w - 1 - dg[i], pk_seed, i, layer,
                          tree, idx) for i in range(len1 + len2))
    node = t(pk_seed, adrs(layer, tree, WOTS_PK, [idx, 0, 0]), ends)
    auth = sig[(len1 + len2) * n:]
    for k in range(hp):
        a_k = auth[k * n:(k + 1) * n]
        pair = node + a_k if (idx >> k) % 2 == 0 else a_k + node
        node = t(pk_seed, adrs(layer, tree, TREE_TYPE, [0, k + 1, idx >> (k + 1)]), pair)
    return node

def ht_verify(m, sig, pk_seed, idx_tree, idx_leaf, root):  # Algorithm 13
    xs = (len1 + len2 + hp) * n
    node = xmss_pk_from_sig(idx_leaf, sig[:xs], m, pk_seed, 0, idx_tree)
    for j in range(1, d):
        idx_leaf, idx_tree = idx_tree % (1 << hp), idx_tree >> hp
        node = xmss_pk_from_sig(idx_leaf, sig[j * xs:(j + 1) * xs], node, pk_seed, j, idx_tree)
    return node == root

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
levels = xmss_tree(sk_seed, pk_seed, 2, 5)
want["xmssroot"] = levels[hp][0]
want["xmsssig"] = xmss_sign(levels, m, sk_seed, pk_seed, 2, 5, 37)
want["htroot"] = xmss_tree(sk_seed, pk_seed, d - 1, 0)[hp][0]
got = {}
for line in open(sys.argv[1]):
    name, value = line.split()
    got[name] = bytes.fromhex(value)
bad = [k for k in want if got.get(k) != want[k]]
if xmss_pk_from_sig(37, got.get("xmsssig", b""), m, pk_seed, 2, 5) != want["xmssroot"]:
    bad.append("xmss root from the signature")
if not ht_verify(m, got.get("htsig", b""), pk_seed, 0x00a1b2c3d4e5f607, 0x5a, want["htroot"]):
    bad.append("hypertree signature (Python verification)")
if bad:
    print("slhdsa_test: differs from the Python implementation of FIPS 205: %s" % bad)
    sys.exit(1)
print("slhdsa_test: %d outputs match the Python implementation of FIPS 205" % len(want))
PY
