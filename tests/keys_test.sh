#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-10
# Authors: kwan, oda, sokpheng001
#
# Builds the kernel's key store (kernel/keys.c) for the host, with the real random
# generator (kernel/random.c) and ChaCha20-Poly1305, and runs tests/keys_test.c.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -DKEYS_TEST -Iinclude tests/keys_test.c \
    kernel/keys.c kernel/random.c lib/sha3.c lib/chacha20poly1305.c -o "$OUT/keys_test"

"$OUT/keys_test"
