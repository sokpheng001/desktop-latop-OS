/*
 * Project: Wyrm OS
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Host tool: turn a raw disk image into a fixed-size VHD, the disk format VirtualBox (and
 * Hyper-V Generation 1) opens as it is. Written from Microsoft's "Virtual Hard Disk Image
 * Format Specification" (version 1.0, 2006): a fixed disk is the raw sectors followed by
 * one 512-byte footer (section "Hard Disk Footer Format", and Appendix "CHS Calculation").
 *
 * Usage: mkvhd IMAGE VHD
 * The VHD is the same for the same image: the time stamp is fixed, and the unique ID is a
 * hash of the image, so each new image gets a new ID (VirtualBox refuses two disks with one
 * ID) while builds stay reproducible.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR_SIZE 512u
#define FOOTER_SIZE 512u

/* Footer fields (all big-endian), by byte offset. */
#define F_COOKIE      0	 /* "conectix" */
#define F_FEATURES    8	 /* 2: the reserved bit, which must always be set */
#define F_VERSION     12 /* file format version 1.0 */
#define F_DATA_OFFSET 16 /* no dynamic header: all ones for a fixed disk */
#define F_TIME	      24 /* seconds since 2000-01-01 00:00 UTC */
#define F_CREATOR_APP 28
#define F_CREATOR_VER 32
#define F_CREATOR_OS  36
#define F_ORIG_SIZE   40
#define F_CUR_SIZE    48
#define F_GEOMETRY    56 /* cylinders (16 bits), heads (8), sectors per track (8) */
#define F_DISK_TYPE   60
#define F_CHECKSUM    64
#define F_UNIQUE_ID   68
#define F_SAVED_STATE 84

#define VHD_FEATURES	 0x00000002u
#define VHD_VERSION	 0x00010000u
#define VHD_FIXED	 2u
#define VHD_CREATOR_VER	 0x00010000u
#define VHD_OS_WINDOWS	 "Wi2k" /* the specification names only Windows and Macintosh */
#define VHD_CREATOR_APP	 "os01"
#define VHD_MAX_CHS_SECS (65535ull * 16 * 255)

static void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (24 - 8 * i));
}

static void put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)(v >> 32));
	put32(p + 4, (uint32_t)v);
}

/* Appendix "CHS Calculation": the geometry a fixed disk of this many sectors reports. */
static uint32_t chs_geometry(uint64_t total)
{
	uint64_t spt, heads, cth;

	if (total > VHD_MAX_CHS_SECS)
		total = VHD_MAX_CHS_SECS;
	if (total >= 65535ull * 16 * 63) {
		spt = 255;
		heads = 16;
		cth = total / spt;
	} else {
		spt = 17;
		cth = total / spt;
		heads = (cth + 1023) / 1024;
		if (heads < 4)
			heads = 4;
		if (cth >= heads * 1024 || heads > 16) {
			spt = 31;
			heads = 16;
			cth = total / spt;
		}
		if (cth >= heads * 1024) {
			spt = 63;
			heads = 16;
			cth = total / spt;
		}
	}
	return (uint32_t)((cth / heads) << 16 | heads << 8 | spt);
}

/* FNV-1a, 64 bits (Fowler, Noll and Vo), with two starting values for 128 bits of ID. */
#define FNV_PRIME 0x100000001b3ull

static void hash_bytes(uint64_t h[2], const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		for (int k = 0; k < 2; k++)
			h[k] = (h[k] ^ p[i]) * FNV_PRIME;
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: mkvhd IMAGE VHD\n");
		return 2;
	}
	FILE *in = fopen(argv[1], "rb");

	if (!in) {
		perror(argv[1]);
		return 1;
	}
	FILE *out = fopen(argv[2], "wb");

	if (!out) {
		perror(argv[2]);
		fclose(in);
		return 1;
	}
	/* Copy the sectors as they are, hashing them for the unique ID. */
	uint64_t h[2] = {0xcbf29ce484222325ull, 0x84222325cbf29ce4ull};
	uint64_t size = 0;
	static uint8_t buf[1 << 16];
	size_t n;

	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		hash_bytes(h, buf, n);
		if (fwrite(buf, 1, n, out) != n) {
			perror(argv[2]);
			return 1;
		}
		size += n;
	}
	if (ferror(in) || size == 0 || size % SECTOR_SIZE) {
		fprintf(stderr, "mkvhd: %s: not a whole number of %u-byte sectors\n", argv[1],
			SECTOR_SIZE);
		return 1;
	}
	fclose(in);

	uint8_t f[FOOTER_SIZE] = {0};

	memcpy(f + F_COOKIE, "conectix", 8);
	put32(f + F_FEATURES, VHD_FEATURES);
	put32(f + F_VERSION, VHD_VERSION);
	put64(f + F_DATA_OFFSET, UINT64_MAX);
	put32(f + F_TIME, 0); /* fixed, for reproducible builds */
	memcpy(f + F_CREATOR_APP, VHD_CREATOR_APP, 4);
	put32(f + F_CREATOR_VER, VHD_CREATOR_VER);
	memcpy(f + F_CREATOR_OS, VHD_OS_WINDOWS, 4);
	put64(f + F_ORIG_SIZE, size);
	put64(f + F_CUR_SIZE, size);
	put32(f + F_GEOMETRY, chs_geometry(size / SECTOR_SIZE));
	put32(f + F_DISK_TYPE, VHD_FIXED);
	put64(f + F_UNIQUE_ID, h[0]);
	put64(f + F_UNIQUE_ID + 8, h[1]);
	/* Mark the ID as a random (version 4) UUID of the RFC 4122 variant. */
	f[F_UNIQUE_ID + 6] = (uint8_t)((f[F_UNIQUE_ID + 6] & 0x0fu) | 0x40u);
	f[F_UNIQUE_ID + 8] = (uint8_t)((f[F_UNIQUE_ID + 8] & 0x3fu) | 0x80u);
	f[F_SAVED_STATE] = 0;

	/* Checksum: the one's complement of the sum of all footer bytes, checksum excluded. */
	uint32_t sum = 0;

	for (unsigned i = 0; i < FOOTER_SIZE; i++)
		sum += f[i];
	put32(f + F_CHECKSUM, ~sum);
	if (fwrite(f, 1, FOOTER_SIZE, out) != FOOTER_SIZE || fclose(out) != 0) {
		perror(argv[2]);
		return 1;
	}
	return 0;
}
