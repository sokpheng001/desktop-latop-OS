#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-08
# Authors: kwan, oda, sokpheng001
#
# Builds the USB mass storage code (drivers/usb/msc.c, drivers/usb/desc.c) for the host
# and runs tests/usbmsc_test.c: wrappers, SCSI answers and stick configurations.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/usbmsc_test.c drivers/usb/msc.c drivers/usb/desc.c -o "$OUT/usbmsc_test"

"$OUT/usbmsc_test"
