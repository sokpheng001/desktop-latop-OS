<!--
  Project: OS-001
  Date: 2026-12-01
  Authors: kwan, oda, sokpheng001
-->

# `board/pc/`

x86_64 PCs with UEFI firmware: VMware Workstation and VirtualBox virtual machines, QEMU's `q35`
machine with OVMF, and real Intel/AMD laptops and desktops. `pc.mk` holds the build rules for
`make BOARD=pc`: the UEFI loader (`boot/uefi/`) is compiled with clang for the UEFI calling
convention and linked into `build/pc/esp/EFI/BOOT/BOOTX64.EFI` with lld-link. `make BOARD=pc run`
boots that folder as a FAT disk in QEMU with OVMF; output appears on the serial port (COM1).

So far the loader reports itself, the firmware and the memory map and stops; the x86_64 kernel
comes next.
