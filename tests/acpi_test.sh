#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-11
# Authors: kwan, oda, sokpheng001
#
# Builds the ACPI table reader (lib/acpi.c) for the host and runs tests/acpi_test.c.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -Iinclude tests/acpi_test.c lib/acpi.c \
    -o "$OUT/acpi_test"

"$OUT/acpi_test"
