#!/bin/sh
# Project: OS-001
# Date: 2026-12-09
# Authors: kwan, oda, sokpheng001
#
# Checks the fixed-size VHD maker (tools/mkvhd.c) against Microsoft's "Virtual Hard Disk
# Image Format Specification" 1.0: the sectors copied unchanged, then a footer whose
# fields, geometry and checksum are checked here independently (geometries worked out by
# hand from the specification's CHS appendix); input that is not whole sectors refused;
# the same image always giving the same VHD, and different images different IDs.

set -eu

HOSTCC=${HOSTCC:-cc}
PYTHON=${PYTHON:-python3}
OUT=build/host
WORK=build/host/vhd_test
mkdir -p "$OUT" "$WORK"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror tools/mkvhd.c -o "$OUT/mkvhd"

# A 64 MiB disk (the size of os001-pc.img), one sector, and 10 MiB of other content.
$PYTHON -c 'import sys; open(sys.argv[1], "wb").write(bytes(range(256)) * (64 * 4096))' "$WORK/a.img"
$PYTHON -c 'import sys; open(sys.argv[1], "wb").write(b"\x55" * 512)' "$WORK/b.img"
$PYTHON -c 'import sys; open(sys.argv[1], "wb").write(bytes([7, 1, 2]) * (10 * 1024 * 1024 // 3) + b"\0" * 1)' "$WORK/c.img"
for n in a b c; do
    "$OUT/mkvhd" "$WORK/$n.img" "$WORK/$n.vhd"
done
"$OUT/mkvhd" "$WORK/a.img" "$WORK/a2.vhd"

fail=0
# Not whole sectors: refused.
$PYTHON -c 'import sys; open(sys.argv[1], "wb").write(b"\1" * 1000)' "$WORK/bad.img"
if "$OUT/mkvhd" "$WORK/bad.img" "$WORK/bad.vhd" 2>/dev/null; then
    echo "  FAIL    vhd: an image of 1000 bytes was accepted"
    fail=1
fi
if "$OUT/mkvhd" "$WORK/missing.img" "$WORK/missing.vhd" 2>/dev/null; then
    echo "  FAIL    vhd: a missing image was accepted"
    fail=1
fi

$PYTHON - "$WORK" <<'EOF' || fail=1
import struct, sys

work = sys.argv[1]
# (image, cylinders, heads, sectors per track), worked out by hand from the CHS appendix:
# 131072 sectors: 17 per track, 7710 cylinders*heads, heads = 8, 963 cylinders.
# 1 sector: 17 per track, heads raised to the minimum of 4, 0 cylinders.
# 20480 sectors: 17 per track, 1204 cylinders*heads, heads = 2 raised to 4, 301 cylinders.
cases = [("a", 963, 8, 17), ("b", 0, 4, 17), ("c", 301, 4, 17)]
bad = 0
ids = {}
for name, cyl, heads, spt in cases:
    raw = open(f"{work}/{name}.img", "rb").read()
    vhd = open(f"{work}/{name}.vhd", "rb").read()
    f = vhd[-512:]
    problems = []
    if len(vhd) != len(raw) + 512 or vhd[:-512] != raw:
        problems.append("sectors not copied unchanged before the footer")
    (cookie, features, version, data_offset, stamp, app, app_ver, host, orig, cur,
     c, h, s, dtype, checksum) = struct.unpack(">8sIIQI4sI4sQQHBBII", f[:68])
    uid = f[68:84]
    want = {
        "cookie": (cookie, b"conectix"), "features": (features, 2),
        "version": (version, 0x00010000), "data offset": (data_offset, 0xFFFFFFFFFFFFFFFF),
        "original size": (orig, len(raw)), "current size": (cur, len(raw)),
        "geometry": ((c, h, s), (cyl, heads, spt)), "disk type": (dtype, 2),
        "saved state": (f[84], 0), "reserved bytes": (f[85:], bytes(427)),
        "UUID version": (uid[6] >> 4, 4), "UUID variant": (uid[8] >> 6, 2),
    }
    for k, (got, exp) in want.items():
        if got != exp:
            problems.append(f"{k} is {got!r}, not {exp!r}")
    total = sum(f[:64]) + sum(f[68:])
    if checksum != (~total) & 0xFFFFFFFF:
        problems.append("checksum wrong")
    ids[name] = uid
    for p in problems:
        print(f"  FAIL    vhd {name}: {p}")
    bad |= bool(problems)
if open(f"{work}/a.vhd", "rb").read() != open(f"{work}/a2.vhd", "rb").read():
    print("  FAIL    vhd: the same image gave two different VHDs")
    bad = 1
if len(set(ids.values())) != len(ids):
    print("  FAIL    vhd: different images got the same unique ID")
    bad = 1
sys.exit(bad)
EOF

[ "$fail" -eq 0 ] || exit 1
echo "  PASS    vhd: footer, geometry, checksum, copy, refusals, reproducible IDs"
