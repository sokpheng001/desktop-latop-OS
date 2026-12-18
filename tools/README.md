<!--
  Project: Wyrm OS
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

- `mkvhd.c`: turns that image into a fixed-size VHD for VirtualBox (`wyrm-pc.vhd`), from
  Microsoft's Virtual Hard Disk Image Format Specification 1.0: the sectors unchanged, then a
  512-byte footer with the size, the CHS geometry from the specification's appendix, a
  checksum and a unique ID hashed from the image (new for each image, the same for the same
  image). Usage: `mkvhd IMAGE VHD`. Checked by `tests/vhd_test.sh`.
- `slhsign.c`: the boot chain's SLH-DSA-SHAKE-256s keys and signatures, with the same
  `lib/slhdsa.c` the loader verifies with. `slhsign keygen PUBLIC SECRET` makes a key pair
  from `/dev/urandom` (the secret key file is mode 0600 and never overwritten);
  `slhsign sign SECRET FILE SIG` signs a file deterministically with the context
  "Wyrm OS kernel"; `slhsign verify PUBLIC FILE SIG` exits 0 only for a valid signature;
  `slhsign pubkey-c PUBLIC OUT` writes the public key as C source, which the `pc` build
  compiles into the loader. The `pc` build signs the kernel with it (`board/pc/README.md`).
  Secret keys must never be committed. Checked by `tests/slhsign_test.sh`.

`tests/gpt_test.sh` checks the kernel's GPT reader on images it makes. The FAT32 test disk is
made by `tests/mkfat32.c`.
