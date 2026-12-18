<!--
  Project: Wyrm OS
  Date: 2026-11-27
  Authors: kwan, oda, sokpheng001
-->

# `tests/disk/`

Files put on the FAT32 test disk (`build/<board>/disk.img`) by `tests/mkfat32.c`, in its
root directory under the same names. `NOTES.TXT` spans several clusters. `CONTROL.TXT`
holds terminal control bytes (ESC, BEL), which `cat` must print as `?`.
