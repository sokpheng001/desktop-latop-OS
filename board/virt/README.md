<!--
  Project: Wyrm OS
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# `board/virt/`

QEMU `virt` board: linker script (load address 0x40080000), `board.mk` driver list, board HAL glue, virtio device discovery from the Device Tree (QEMU runs with a 64 MiB FAT32 test disk), and the screen: QEMU's `ramfb` display (`-device ramfb`) at 1024x768, set up through the `fw_cfg` device found in the Device Tree. A virtio keyboard (`-device virtio-keyboard-device`) is found among the virtio slots and delivers keys by interrupt. The interrupt controller is QEMU's default GICv2 or, with `gic-version=3`, a GICv3 (`drivers/gicv3/`, redistributors from 0x080a0000); the board tells them apart by the distributor's peripheral ID. PCI Express devices are found through the generic host bridge's configuration space, named by the device tree or the ACPI MCFG, and listed in the boot report; virtio disks and keyboards over PCI use the PC's `virtio_pci` driver, NVMe SSDs its `nvme` driver, SATA disks its `ahci` driver, and USB controllers (keyboards, mice, sticks) its `xhci` driver. Started without firmware, the kernel numbers the bridges' buses and places the devices' BARs itself, in the 32-bit memory window the device tree names. A driver may only map a BAR inside the host bridge's memory windows (from the device tree's `ranges` or the DSDT's `_CRS`).
