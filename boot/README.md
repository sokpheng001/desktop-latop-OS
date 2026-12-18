<!--
  Project: Wyrm OS
  Date: 2026-12-01
  Authors: kwan, oda, sokpheng001
-->

# `boot/`

Boot loaders for machines whose firmware does not start the kernel directly.

- `uefi/`: the Wyrm OS UEFI loader for x86_64 PCs (`BOOTX64.EFI`), written from the UEFI 2.10
  specification. `efi.h` declares the firmware tables and protocols it uses; `loader.c` is the program: it
  loads `\WYRM\KERNEL.ELF`, leaves the firmware and starts the kernel with a `struct boot_info`
  (`include/boot_info.h`, shared with the AArch64 loader).
- `uefi-aarch64/`: the Wyrm OS UEFI loader for 64-bit ARM machines (`BOOTAA64.EFI`, Phase 9),
  built with `make BOARD=virt uefi` (clang, aarch64 Windows/COFF target, and lld-link) and
  booted on edk2 with `make BOARD=virt uefi-run`. It reports itself, the UEFI version and
  firmware, the free memory in the firmware's map and the ACPI and device tree tables it finds,
  then reads, checks and loads the board's kernel (signed like the PC's). Given a device tree
  (QEMU with `acpi=off`, as `uefi-run` uses), it leaves the firmware, turns the MMU and caches
  off and starts the kernel with that device tree in `x0`, as the arm64 boot protocol expects,
  and a `struct boot_info` with the UEFI memory map, the screen (GOP) and the ACPI root pointer
  in `x1` (0 under that protocol);
  with ACPI tables only, it stops until the kernel can find its hardware through ACPI.
- `uefi/kload.c`: what both loaders share: reading `\WYRM\KERNEL.ELF` and `KERNEL.SIG` from the
  boot disk, the SLH-DSA signature check over the whole file before any of it is parsed, and
  loading the ELF segments at their physical addresses. Each loader provides `loader_puts`
  (its console) and `loader_halt` (how its CPU stops).
