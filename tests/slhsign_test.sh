#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-09
# Authors: kwan, oda, sokpheng001
#
# Checks the boot chain's signing tool (tools/slhsign.c, SLH-DSA-SHAKE-256s): key pairs of
# the right sizes, the secret key readable by its owner only, no key ever overwritten, two
# key pairs different; signatures of the right size, the same for the same file (signing is
# deterministic), and valid; a changed file, a changed or shortened signature, and another
# key's public key all rejected; the public key written as C source for the loader holds
# the key's 64 bytes in order and compiles, and a key of the wrong size is refused.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
WORK=$OUT/slhsign_test
mkdir -p "$OUT"
rm -rf "$WORK"
mkdir -p "$WORK"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -Iinclude tools/slhsign.c lib/slhdsa.c lib/sha3.c \
    -o "$OUT/slhsign"
S="$OUT/slhsign"

fail=0
bad() {
    echo "  FAIL    slhsign: $1"
    fail=1
}
size() { wc -c < "$1" | tr -d ' '; }

"$S" keygen "$WORK/a.pub" "$WORK/a.key"
"$S" keygen "$WORK/b.pub" "$WORK/b.key"
[ "$(size "$WORK/a.pub")" = 64 ] || bad "public key is not 64 bytes"
[ "$(size "$WORK/a.key")" = 128 ] || bad "secret key is not 128 bytes"
case "$(ls -l "$WORK/a.key")" in
-rw-------*) ;;
*) bad "secret key is readable by others" ;;
esac
cmp -s "$WORK/a.pub" "$WORK/b.pub" && bad "two key pairs are the same"
cp "$WORK/a.key" "$WORK/a.key.orig"
if "$S" keygen "$WORK/c.pub" "$WORK/a.key" 2>/dev/null; then
    bad "an existing secret key was overwritten"
fi
cmp -s "$WORK/a.key" "$WORK/a.key.orig" || bad "an existing secret key was changed"

printf 'Wyrm OS test kernel\n' > "$WORK/kernel"
head -c 5000 /dev/urandom >> "$WORK/kernel"
"$S" sign "$WORK/a.key" "$WORK/kernel" "$WORK/kernel.sig"
"$S" sign "$WORK/a.key" "$WORK/kernel" "$WORK/kernel2.sig"
[ "$(size "$WORK/kernel.sig")" = 29792 ] || bad "signature is not 29792 bytes"
cmp -s "$WORK/kernel.sig" "$WORK/kernel2.sig" || bad "signing the same file twice differs"
"$S" verify "$WORK/a.pub" "$WORK/kernel" "$WORK/kernel.sig" || bad "a valid signature was rejected"

# Rejections: each must fail.
cp "$WORK/kernel" "$WORK/kernel.changed"
printf 'X' | dd of="$WORK/kernel.changed" bs=1 seek=100 conv=notrunc 2>/dev/null
cp "$WORK/kernel.sig" "$WORK/sig.changed"
printf 'X' | dd of="$WORK/sig.changed" bs=1 seek=20000 conv=notrunc 2>/dev/null
head -c 29791 "$WORK/kernel.sig" > "$WORK/sig.short"
cat "$WORK/kernel.sig" > "$WORK/sig.long"
printf '\0' >> "$WORK/sig.long"
for t in "a.pub kernel.changed kernel.sig:a changed file" \
    "a.pub kernel sig.changed:a changed signature" \
    "a.pub kernel sig.short:a signature one byte short" \
    "a.pub kernel sig.long:a signature one byte long" \
    "b.pub kernel kernel.sig:another key's public key"; do
    set -- ${t%%:*}
    if "$S" verify "$WORK/$1" "$WORK/$2" "$WORK/$3" 2>/dev/null; then
        bad "${t#*:} was accepted"
    fi
done
if "$S" sign "$WORK/missing.key" "$WORK/kernel" "$WORK/x.sig" 2>/dev/null; then
    bad "signing with a missing key succeeded"
fi

# The public key as C source (board/pc/pc.mk builds it into the loader).
"$S" pubkey-c "$WORK/a.pub" "$WORK/key.c"
[ "$(grep -o '0x[0-9a-f][0-9a-f]' "$WORK/key.c" | sed 's/^0x//' | tr -d '\n')" = \
    "$(od -An -v -tx1 "$WORK/a.pub" | tr -d ' \n')" ] || bad "pubkey-c did not write the key's bytes in order"
$HOSTCC -std=c17 -Wall -Wextra -Werror -Iinclude -c "$WORK/key.c" -o "$WORK/key.o" ||
    bad "pubkey-c output does not compile"
head -c 63 "$WORK/a.pub" > "$WORK/short.pub"
if "$S" pubkey-c "$WORK/short.pub" "$WORK/short.c" 2>/dev/null; then
    bad "pubkey-c accepted a 63-byte key"
fi

[ "$fail" -eq 0 ] || exit 1
echo "  PASS    slhsign: key pairs, deterministic signatures, rejections, key as C source"
