<!--
  Project: OS-001
  Date: 2026-12-01
  Authors: kwan, oda, sokpheng001
-->

# `boot/`

Boot loaders for machines whose firmware does not start the kernel directly.

- `uefi/`: the OS-001 UEFI loader for x86_64 PCs (`BOOTX64.EFI`), written from the UEFI 2.10
  specification. `efi.h` declares the firmware tables and protocols it uses; `loader.c` is the program: it
  loads `\OS001\KERNEL.ELF`, leaves the firmware and starts the kernel with a `struct boot_info`
  (`include/arch/x86_64/boot_info.h`).
- `uefi-aarch64/`: the OS-001 UEFI loader for 64-bit ARM machines (`BOOTAA64.EFI`, Phase 9),
  built with `make BOARD=virt uefi` (clang, aarch64 Windows/COFF target, and lld-link) and
  booted on edk2 with `make BOARD=virt uefi-run`. Part 1: it reports itself, the UEFI version
  and firmware, the free memory in the firmware's map and the ACPI and device tree tables it
  finds, then stops; it shares `uefi/efi.h` with the PC loader. Loading the kernel is the next
  step.
