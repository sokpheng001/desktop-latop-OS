<!--
  Project: Wyrm OS
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# `board/rpi4/`

Raspberry Pi 4 board: linker script (load address 0x80000), `board.mk` driver list, board HAL glue, and the SD card (EMMC2, or the older EMMC controller where QEMU attaches it; QEMU runs with a 64 MiB FAT32 test card), and the screen: a 1024x768 framebuffer the VideoCore firmware sets up in GPU memory, asked for through the mailbox. Not yet checked on a real Pi: there the firmware returns bus addresses, which the driver converts.
