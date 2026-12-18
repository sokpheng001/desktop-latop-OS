<!--
  Project: Wyrm OS
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# Wyrm OS — Hardware Targets

Wyrm OS is a **desktop/laptop** OS (not mobile). One codebase builds a separate kernel per platform.

## Target platforms

| Priority | Platform | CPU | Boot | Role |
|---|---|---|---|---|
| 1 | Raspberry Pi 4 / 5 | AArch64 | Pi firmware | First real-hardware boot |
| 1 | QEMU `virt` (and UTM on Apple Silicon Macs) | AArch64 | Direct / UEFI | Daily development; near-native speed on Apple Silicon |
| 2 | x86_64 desktops and laptops | x86_64 | UEFI | Main real-world desktop target |
| 2 | PC virtual machines (VMware, VirtualBox, QEMU/KVM, Hyper-V) | x86_64 | UEFI | Same `pc` image as real PCs |
| 3 | ARM laptops (e.g. Snapdragon X) | AArch64 | UEFI + ACPI | Later |
| ✗ | Apple Silicon Macs (bare metal) | AArch64 | iBoot | Not planned: undocumented hardware. Supported as a **VM guest** only |

No legacy BIOS. Pi firmware or UEFI only.

## Virtual machines on Apple Silicon Macs

What each virtual machine gives an ARM guest, what Wyrm OS uses of it, and the boot run
that stands in for it. None of these has been checked on a real Mac yet (roadmap
Phase 9, part 6).

| Virtual machine | Boot disk | Serial port | Keyboard, pointer | Random source | Boot run |
|---|---|---|---|---|---|
| UTM, QEMU backend (Apple's hypervisor) | virtio-blk, the disk image | PL011 (SPCR) | USB keyboard, USB tablet | virtio-rng | `virt-uefihvf`, `virt-uefiboot`, `virt-usbtablet` |
| UTM, Apple backend (Virtualization framework) | virtio-blk | virtio console | USB keyboard, USB tablet | virtio entropy | `virt-vconsole`; ACPI-only boots touch no fixed address |
| Parallels Desktop | SATA (AHCI) or virtio: no NVMe on Apple Silicon ([Parallels KB 128914](https://kb.parallels.com/en/128914)) | not documented | USB | not documented | `virt-uefisata` |

Notes:
- Parallels gives Linux ARM guests a virtio GPU ([Parallels KB 128518](https://kb.parallels.com/en/128518)).
  Wyrm OS draws on the firmware's screen (GOP) and needs no GPU driver.
- QEMU's AArch64 firmware (edk2) has no SATA driver, so `virt-uefisata` starts the loader
  from a second disk; the kernel then finds the image's GPT partition on the SATA disk.
  Parallels' own firmware is expected to boot from SATA directly.
- A Parallels forum report says ARM guests see processor features in the ID registers
  that the processor lacks (SVE2). Wyrm OS does not use SVE.

## Minimum requirements

| Component | Base OS | AI-lite | AI-full |
|---|---|---|---|
| CPU | 64-bit, 1 core | 4 cores with NEON / AVX2 | 4+ cores |
| RAM | 512 MB | 4 GB | 8 GB+ |
| Storage | 1 GB | 8 GB | 16 GB+ |
| Display | HDMI / built-in panel (framebuffer) | same | same |
| Input | USB keyboard + mouse | same | same |

## Hardware support roadmap

1. Serial console (UART / COM port): debug output
2. Timer + interrupts (ARM generic timer + GIC; x86 APIC)
3. MMU / paging
4. Framebuffer display
5. USB keyboard and mouse (HID)
6. Storage: SD card (Pi), virtio-blk (VM), then AHCI / NVMe (PC)
7. File system
8. Multi-core (SMP), needed for AI performance
9. Vector math (NEON / AVX) in user space, for AI inference
10. Networking: Ethernet, then Wi-Fi
11. Laptop features: ACPI power, battery, sleep/wake
12. Audio
13. GPU compute, for faster AI (long-term)

## Source layout

```
arch/<cpu>/      CPU-specific: boot assembly, exceptions, MMU
board/<board>/   Board-specific: addresses, HAL implementation
boot/uefi/       The UEFI loader for x86_64 PCs (BOOTX64.EFI)
kernel/          Portable core: never touches hardware directly
drivers/         Device drivers
fs/              File systems (FAT32), on top of the block device layer
user/            User programs stored on disk as flat binaries
lib/             Our own libc subset (printf, memcpy, ...)
docs/            Design documents
```

Build: `make BOARD=rpi4`, `make BOARD=virt`, `make BOARD=pc` (later).
