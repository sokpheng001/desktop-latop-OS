#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-10
# Authors: kwan, oda, sokpheng001
#
# Builds ChaCha20-Poly1305 (lib/chacha20poly1305.c) for the host and runs
# tests/chacha20poly1305_test.c against RFC 8439's test vectors (tests/vectors/rfc8439.txt).
# Then 300 random messages (0-1100 bytes, with 0-100 bytes of additional data, random keys
# and nonces) are sealed by our code and compared with the Python cryptography package's
# ChaCha20Poly1305 (OpenSSL), an implementation written independently of ours.

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -Iinclude tests/chacha20poly1305_test.c \
    lib/chacha20poly1305.c -o "$OUT/chacha20poly1305_test"

"$OUT/chacha20poly1305_test" tests/vectors/rfc8439.txt

if ! $PYTHON -c 'import cryptography.hazmat.primitives.ciphers.aead' 2>/dev/null; then
    echo "  FAIL    chacha20poly1305: the Python cryptography package is needed (python3-cryptography)"
    exit 1
fi
$PYTHON - "$OUT/chacha20poly1305_test" <<'PY'
import os, random, subprocess, sys
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

rng = random.Random(8439)
cases = []
for i in range(300):
    n = rng.choice([0, 1, 15, 16, 17, 63, 64, 65, 127, 128, 129]) if i < 60 else rng.randrange(1100)
    cases.append((os.urandom(32), os.urandom(12), os.urandom(rng.randrange(101)), os.urandom(n)))
h = lambda b: b.hex() if b else "-"
inp = "".join(f"{h(k)} {h(nc)} {h(a)} {h(p)}\n" for k, nc, a, p in cases)
out = subprocess.run([sys.argv[1], "aead"], input=inp, capture_output=True, text=True, check=True)
lines = out.stdout.split("\n")[:-1]
assert len(lines) == len(cases), "wrong number of results"
for (k, nc, a, p), line in zip(cases, lines):
    want = ChaCha20Poly1305(k).encrypt(nc, p, a or None)
    ct, tag = line.split(" ")
    got = (b"" if ct == "-" else bytes.fromhex(ct)) + bytes.fromhex(tag)
    if got != want:
        print(f"  FAIL    chacha20poly1305: differs from OpenSSL for {len(p)} bytes, {len(a)} bytes of AAD")
        sys.exit(1)
print(f"  PASS    chacha20poly1305: {len(cases)} random messages equal to OpenSSL's")
PY
