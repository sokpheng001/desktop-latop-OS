# Project: Wyrm OS
# Date: 2026-12-08
# Authors: kwan, oda, sokpheng001
#
# Gives partition 1 of a GPT disk image a new unique partition GUID, in both the primary
# and the backup table, and recomputes their CRC-32s (UEFI 2.10, 5.3). The boot tests
# use it to make a second boot disk that differs from the first only in that GUID.
# Usage: set_part_guid.py IMAGE HEX32   (the GUID's 16 bytes as stored on the disk)
import struct
import sys
import zlib

SECTOR = 512


def fix_table(f, header_lba, guid):
    f.seek(header_lba * SECTOR)
    hdr = bytearray(f.read(SECTOR))
    if hdr[:8] != b"EFI PART":
        sys.exit("set_part_guid: no GPT header at sector %d" % header_lba)
    hdr_size, = struct.unpack_from("<I", hdr, 12)
    entries_lba, = struct.unpack_from("<Q", hdr, 72)
    count, size = struct.unpack_from("<II", hdr, 80)
    f.seek(entries_lba * SECTOR)
    entries = bytearray(f.read(count * size))
    entries[16:32] = guid  # entry 1: unique partition GUID
    f.seek(entries_lba * SECTOR)
    f.write(entries)
    struct.pack_into("<I", hdr, 88, zlib.crc32(entries) & 0xffffffff)
    struct.pack_into("<I", hdr, 16, 0)
    struct.pack_into("<I", hdr, 16, zlib.crc32(bytes(hdr[:hdr_size])) & 0xffffffff)
    f.seek(header_lba * SECTOR)
    f.write(hdr)
    backup_lba, = struct.unpack_from("<Q", hdr, 32)
    return backup_lba


def main():
    path, guid = sys.argv[1], bytes.fromhex(sys.argv[2])
    if len(guid) != 16:
        sys.exit("set_part_guid: the GUID must be 16 bytes")
    with open(path, "r+b") as f:
        backup = fix_table(f, 1, guid)
        fix_table(f, backup, guid)


main()
