#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-03
# Authors: kwan, oda, sokpheng001
#
# Builds the GPT reader (kernel/gpt.c) and the FAT32 reader for the host and runs
# tests/gpt_test.c on a disk image made by tools/mkdisk.c, then damages it in many ways.
# Our memset/memcpy/strlen are renamed so they do not collide with the host C library.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror tools/mkdisk.c -o "$OUT/mkdisk"
"$OUT/mkdisk" "$OUT/gpt_test.img" 40 HELLO.TXT=tests/disk/HELLO.TXT \
    EFI/BOOT/NOTES.TXT=tests/disk/NOTES.TXT

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
    -Dmemset=lib_memset -Dmemcpy=lib_memcpy -Dstrlen=lib_strlen \
    -Iinclude \
    tests/gpt_test.c kernel/gpt.c lib/crc32.c fs/fat32.c kernel/block.c lib/string.c \
    -o "$OUT/gpt_test"

"$OUT/gpt_test" "$OUT/gpt_test.img"
