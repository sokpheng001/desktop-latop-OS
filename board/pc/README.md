<!--
  Project: OS-001
  Date: 2026-12-01
  Authors: kwan, oda, sokpheng001
-->

# `board/pc/`

x86_64 PCs with UEFI firmware: VMware Workstation and VirtualBox virtual machines, QEMU's `q35`
machine with OVMF, and real Intel/AMD laptops and desktops. `pc.mk` holds the build rules for
`make BOARD=pc`: the UEFI loader (`boot/uefi/`) is compiled with clang for the UEFI calling
convention and linked into `build/pc/esp/EFI/BOOT/BOOTX64.EFI` with lld-link; the kernel
(`arch/x86_64/`, for now its first stage) is compiled with clang for x86_64 ELF, linked at
physical 2 MiB with ld.lld and installed as `build/pc/esp/OS001/KERNEL.ELF`. `make BOARD=pc run`
boots that folder as a FAT disk in QEMU with OVMF; output appears on the serial port (COM1).

The loader loads the kernel, leaves the firmware and starts it with the memory map and screen;
the kernel loads its own GDT, TSS and IDT, reports what it was handed, starts the page
allocator over the usable RAM, switches to its own least-privilege page tables with the CPU's
protections on (NX, SMEP, SMAP, UMIP where available), shows its console on the UEFI framebuffer,
reads the ACPI tables, sets up the I/O APICs with every input masked, starts a 100 Hz tick from the local APIC timer and idles. `hal.c` implements the HAL's interrupts and timer for PCs. CPU exceptions are reported
on COM1. `make run` uses QEMU's `-cpu max`, which has all of these protections. Self-test
kernels: `make BOARD=pc KERNEL_TEST=<name>` with `fault`, `stack`, `pmm`, `rodata`, `nx`,
`null`, `guard`, `irq`, `timer` or `ioapic`. The keyboard and disk follow.
