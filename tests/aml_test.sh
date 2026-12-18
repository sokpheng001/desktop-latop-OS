#!/bin/sh
# Project: Wyrm OS
# Date: 2026-12-09
# Authors: kwan, oda, sokpheng001
#
# Builds the \_S5 search in ACPI Machine Language (lib/aml.c) for the host and runs
# tests/aml_test.c.

set -eu

HOSTCC=${HOSTCC:-cc}
OUT=build/host
mkdir -p "$OUT"

$HOSTCC -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -Iinclude \
    tests/aml_test.c lib/aml.c -o "$OUT/aml_test"

"$OUT/aml_test"
