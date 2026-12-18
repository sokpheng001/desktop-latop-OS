#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-08
# Authors: kwan, oda, sokpheng001
#
# Builds the USB HID boot protocol code (drivers/usb/hid.c) and the pointer layer
# (kernel/pointer.c) for the host and runs tests/usbhid_test.c: key usages, keyboard and
# mouse reports, the pointer, configuration descriptors, and tablet report descriptors
# (drivers/usb/report.c).

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/usbhid_test.c drivers/usb/hid.c drivers/usb/desc.c drivers/usb/report.c \
    kernel/pointer.c -o "$OUT/usbhid_test"

"$OUT/usbhid_test"
