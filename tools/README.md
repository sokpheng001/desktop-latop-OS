<!--
  Project: OS-001
  Date: 2026-12-03
  Authors: kwan, oda, sokpheng001
-->

# `tools/`

Host tools used by the build (compiled with the host's C compiler into `build/host/`).

- `mkdisk.c`: makes the bootable PC disk image for `make BOARD=pc image`. The disk has a GUID
  Partition Table (UEFI 2.10, chapter 5) with a protective MBR and a backup table at the end,
  and one EFI system partition from 1 MiB, formatted FAT32, holding the given files in
  folders. The same inputs give the same image (fixed GUIDs, serial number and dates).
  Usage: `mkdisk IMAGE SIZE_MIB DEST=SOURCE...`.

`tests/gpt_test.sh` checks the kernel's GPT reader on images it makes. The FAT32 test disk is
made by `tests/mkfat32.c`.
