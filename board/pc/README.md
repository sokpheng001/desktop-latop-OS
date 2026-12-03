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

The loader loads the kernel, leaves the firmware and starts it with the memory map, the
screen and the ACPI root pointer. The kernel:

- loads its own GDT, TSS and IDT and reports what it was handed;
- starts the page allocator over the usable RAM and switches to its own least-privilege page
  tables, with the CPU's protections on (NX, SMEP, SMAP, UMIP where available);
- shows its console on the UEFI framebuffer (and COM1);
- reads the ACPI tables and sets up the I/O APICs with every input masked;
- finds the PCI devices through the PCI Express configuration space (MCFG), behind
  bridges too;
- reads SATA disks through AHCI (read-only) and mounts the FAT32 volume on them (in QEMU
  the test disk is the second SATA disk);
- can run programs in ring 3 with system calls (`SYSCALL`), if the CPU is not open to
  Meltdown (the boot report says whether programs are allowed and why);
- starts `HELLO.BIN` (`user/x86_64/hello.S`) from the first FAT32 volume, allowed to print
  only, then the shell (`help` lists the commands) on the keyboard, screen and COM1;
- starts a 100 Hz tick from the local APIC timer and turns on the PS/2 keyboard.

`hal.c` implements the HAL's console, interrupts and timer for PCs. CPU exceptions are
reported on the console. `make run` uses QEMU's `-cpu max`, which has all of these
protections. Self-test kernels: `make BOARD=pc KERNEL_TEST=<name>` with `fault`, `stack`,
`pmm`, `rodata`, `nx`, `null`, `guard`, `irq`, `timer`, `ioapic`, `keyboard`, `smash`,
`heapsmash`, `kstack`, `disk` or `user`. The disk follows.
