<!--
  Project: Wyrm OS
  Date: 2026-11-30
  Authors: kwan, oda, sokpheng001
-->

# `fs/`

File systems, on top of the block device layer (`include/block.h`). No hardware access here.

- `fat32.c`: read-only FAT32 (`include/fs/fat32.h`), from Microsoft's FAT32 specification,
  version 1.03. Mounts a volume, finds a file in the root directory by its 8.3 name (any letter
  case) and reads it. Every value read from the disk is checked first, so a damaged volume
  makes a call fail instead of reading outside the volume or looping. Tested on the host by
  `tests/fat32_test.sh` and in QEMU by the `disk` boot runs.
