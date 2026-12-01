<!--
  Project: OS-001
  Date: 2026-12-01
  Authors: kwan, oda, sokpheng001
-->

# `boot/`

Boot loaders for machines whose firmware does not start the kernel directly.

- `uefi/`: the OS-001 UEFI loader for x86_64 PCs (`BOOTX64.EFI`), written from the UEFI 2.10
  specification. `efi.h` declares the firmware tables it uses; `loader.c` is the program.
