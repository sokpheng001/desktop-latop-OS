#!/bin/sh
# Project: Wyrm OS
# Date: 2026-11-30
# Authors: kwan, oda, sokpheng001
#
# Builds the FAT32 reader (fs/fat32.c) for the host and runs tests/fat32_test.c on a
# volume made by tests/mkfat32.c from the files in tests/disk/. Our memset/memcpy/strlen
# are renamed so they do not collide with the host C library linked into the test.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
# Big enough for FAT32 (at least 65525 clusters), small enough to hold in memory. The
# last TAIL sectors lie on the disk but outside the volume.
SECTORS=70000
TAIL=64
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror tests/mkfat32.c -o "$OUT/mkfat32"
"$OUT/mkfat32" "$OUT/fat32_test.img" $SECTORS $TAIL tests/disk/*.TXT

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
    -Dmemset=lib_memset -Dmemcpy=lib_memcpy -Dstrlen=lib_strlen \
    -Iinclude \
    tests/fat32_test.c fs/fat32.c kernel/block.c lib/string.c -o "$OUT/fat32_test"

"$OUT/fat32_test" "$OUT/fat32_test.img" tests/disk
