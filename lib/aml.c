/*
 * Project: Wyrm OS
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Finds the \_S5 sleep type values in ACPI Machine Language, written from the ACPI
 * Specification 6.5, section 20 (AML grammar: 20.2.5.1 NameOp, 20.2.5.4 PackageOp and
 * PkgLength, 20.2.3 data objects) and 7.4.2 (the \_Sx objects). There is no AML
 * interpreter: the firmware's definition Name (_S5_, Package () {...}) is found by its
 * bytes, which is how every firmware writes it in practice; a \_S5 computed by a method
 * is not supported. Devices are found the same way: Name (_HID, ...) or Name (_CID,
 * ...) with the ID as a string or in EISA form (6.1.2, 6.1.5; _CID also a package of
 * IDs), then the device's Name (_CRS, Buffer (...) {...}), its resource descriptors
 * read as 6.4 describes (6.4.3.4 Memory32Fixed, 6.4.3.6 Extended Interrupt).
 */

#include "lib/aml.h"

#define AML_NAME_OP	  0x08u
#define AML_ROOT_CHAR	  0x5cu /* '\' */
#define AML_PACKAGE_OP	  0x12u
#define AML_ZERO_OP	  0x00u
#define AML_ONE_OP	  0x01u
#define AML_BYTE_PREFIX	  0x0au
#define AML_WORD_PREFIX	  0x0bu
#define AML_DWORD_PREFIX  0x0cu
#define SLP_TYP_MAX	  7u /* SLP_TYPx is a 3-bit field (4.8.3.2.1) */
#define AML_STRING_PREFIX 0x0du
#define AML_BUFFER_OP	  0x11u

/* Resource descriptors (6.4): small items have bit 7 clear, large items set. */
#define RES_LARGE	  0x80u
#define RES_SMALL_END	  0x0fu /* small item name (bits 6:3) of the end tag */
#define RES_MEM32_FIXED	  0x86u
#define RES_EXT_IRQ	  0x89u
#define MEM32_FIXED_LEN	  9u
#define EXT_IRQ_LEN_MIN	  6u
#define CRS_SEARCH_WINDOW 512u	/* how far after a _HID its _CRS may be */
#define AML_EXT_OP	  0x5bu /* DeviceOp is ExtOpPrefix 0x82 (ACPI 6.5, 20.2.5.2) */
#define AML_DEVICE_OP	  0x82u
#define RES_WORD_ADDR	  0x88u /* address space descriptors (6.4.3.5.1-3) */
#define RES_DWORD_ADDR	  0x87u
#define RES_QWORD_ADDR	  0x8au
#define WORD_ADDR_LEN	  0x0du
#define DWORD_ADDR_LEN	  0x17u
#define QWORD_ADDR_LEN	  0x2bu
#define ADDR_TYPE_MEMORY  0u

/* One integer data object at aml[*at] (ZeroOp, OneOp or a byte, word or dword
 * constant); false if there is none or it runs past len. */
static bool read_int(const u8 *aml, u32 len, u32 *at, u32 *v)
{
	u32 p = *at, n;

	if (p >= len)
		return false;
	switch (aml[p]) {
	case AML_ZERO_OP:
		*v = 0;
		*at = p + 1;
		return true;
	case AML_ONE_OP:
		*v = 1;
		*at = p + 1;
		return true;
	case AML_BYTE_PREFIX:
		n = 1;
		break;
	case AML_WORD_PREFIX:
		n = 2;
		break;
	case AML_DWORD_PREFIX:
		n = 4;
		break;
	default:
		return false;
	}
	if (n > len - p - 1)
		return false;
	*v = 0;
	for (u32 i = 0; i < n; i++)
		*v |= (u32)aml[p + 1 + i] << (8 * i);
	*at = p + 1 + n;
	return true;
}

/* PkgLength at aml[*at] (20.2.4): its value, *at moved past it; false if it runs past len. */
static bool read_pkglen(const u8 *aml, u32 len, u32 *at, u32 *v)
{
	u32 p = *at;

	if (p >= len)
		return false;

	u32 extra = aml[p] >> 6u;

	if (extra > len - p - 1)
		return false;
	if (!extra) {
		*v = aml[p] & 0x3fu;
	} else {
		*v = aml[p] & 0x0fu;
		for (u32 i = 0; i < extra; i++)
			*v |= (u32)aml[p + 1 + i] << (4 + 8 * i);
	}
	*at = p + 1 + extra;
	return true;
}

/* The package after the name at aml[at]: its first one or two integers. */
static bool read_package(const u8 *aml, u32 len, u32 at, u8 *typ_a, u8 *typ_b)
{
	if (at >= len || aml[at] != AML_PACKAGE_OP)
		return false;
	at++;
	if (at >= len)
		return false;
	/* PkgLength: bits 7-6 of the lead byte count the bytes that follow it (20.2.4). */
	at += 1 + (aml[at] >> 6u); /* at most 4 bytes on: the check below covers it */
	if (at >= len || aml[at] == 0)
		return false; /* NumElements: an empty package has no values */
	u32 count = aml[at++], a, b;

	if (!read_int(aml, len, &at, &a) || a > SLP_TYP_MAX)
		return false;
	b = a;
	if (count >= 2 && (!read_int(aml, len, &at, &b) || b > SLP_TYP_MAX))
		return false;
	*typ_a = (u8)a;
	*typ_b = (u8)b;
	return true;
}

bool aml_find_s5(const u8 *aml, u32 len, u8 *typ_a, u8 *typ_b)
{
	for (u32 i = 1; len >= 4 && i <= len - 4; i++) {
		if (aml[i] != '_' || aml[i + 1] != 'S' || aml[i + 2] != '5' || aml[i + 3] != '_')
			continue;
		/* Name (_S5_ ...) or Name (\_S5_ ...): the name must follow a NameOp. */
		bool named = aml[i - 1] == AML_NAME_OP ||
			     (i >= 2 && aml[i - 1] == AML_ROOT_CHAR && aml[i - 2] == AML_NAME_OP);

		if (named && read_package(aml, len, i + 4, typ_a, typ_b))
			return true;
	}
	return false;
}

static bool name_at(const u8 *aml, u32 len, u32 i, const char *name)
{
	if (i + 5 > len || aml[i] != AML_NAME_OP)
		return false;
	for (int k = 0; k < 4; k++)
		if (aml[i + 1 + k] != (u8)name[k])
			return false;
	return true;
}

static u32 rd_le(const u8 *p, u32 n)
{
	u32 v = 0;

	for (u32 i = 0; i < n; i++)
		v |= (u32)p[i] << (8 * i);
	return v;
}

/* Read the resource template of Name (_CRS, Buffer ...) at aml[at] into *d. */
static bool read_crs(const u8 *aml, u32 len, u32 at, struct aml_mmio_device *d)
{
	u32 p = at + 5, pkg, start, size;

	if (p >= len || aml[p] != AML_BUFFER_OP)
		return false;
	p++;
	start = p;
	if (!read_pkglen(aml, len, &p, &pkg) || pkg > len - start || !read_int(aml, len, &p, &size))
		return false;

	u32 end = start + pkg; /* the buffer's bytes end with its package */
	bool mem = false;

	if (size < end - p)
		end = p + size;
	*d = (struct aml_mmio_device){0};
	while (p < end) {
		u8 tag = aml[p];

		if (!(tag & RES_LARGE)) {
			if (((tag >> 3) & 0xfu) == RES_SMALL_END)
				break;
			p += 1 + (tag & 7u);
			continue;
		}
		if (end - p < 3)
			return false;

		u32 n = rd_le(aml + p + 1, 2);

		if (n > end - p - 3)
			return false;

		const u8 *b = aml + p + 3;

		if (tag == RES_MEM32_FIXED && n >= MEM32_FIXED_LEN && !mem) {
			d->base = rd_le(b + 1, 4);
			d->size = rd_le(b + 5, 4);
			mem = true;
		} else if (tag == RES_EXT_IRQ && n >= EXT_IRQ_LEN_MIN && b[1] >= 1 && !d->has_irq) {
			d->gsiv = rd_le(b + 2, 4);
			d->has_irq = true;
		}
		p += 3 + n;
	}
	return mem && d->size;
}

/*
 * The 32-bit EISA form of id (ACPI 6.5, 6.1.5 and 19.6.37 EISAID): three capital
 * letters, 5 bits each ('A' = 1), then four hexadecimal digits, stored so that the
 * bytes in memory read: letters (2 bytes, big-endian), product number (2 bytes,
 * big-endian). "PNP0D10" is 0x100dd041. False if id is not of that form.
 */
static bool eisa_id(const char *id, u32 hlen, u32 *v)
{
	u32 letters = 0, product = 0;

	if (hlen != 7)
		return false;
	for (u32 i = 0; i < 3; i++) {
		if (id[i] < 'A' || id[i] > 'Z')
			return false;
		letters = letters << 5 | (u32)(id[i] - 'A' + 1);
	}
	for (u32 i = 3; i < 7; i++) {
		char c = id[i];
		u32 d;

		if (c >= '0' && c <= '9')
			d = (u32)(c - '0');
		else if (c >= 'A' && c <= 'F')
			d = (u32)(c - 'A' + 10);
		else
			return false;
		product = product << 4 | d;
	}
	*v = (letters >> 8) | (letters & 0xffu) << 8 | (product >> 8) << 16 |
	     (product & 0xffu) << 24;
	return true;
}

/* What a device is searched for: its ID as a string, and in EISA form if it has one. */
struct want_id {
	const char *id;
	u32 len;
	u32 eisa;
	bool has_eisa;
};

/*
 * Whether the ID object at aml[p] is want, the next object's position in *next: a
 * string, an EISA ID (DWordConst), or (packages allowed, as _CID may be, 6.1.2) a
 * package of those. Nothing past len is read.
 */
static bool id_object(const u8 *aml, u32 len, u32 p, const struct want_id *want, bool packages,
		      u32 *next)
{
	if (p >= len)
		return false;
	if (aml[p] == AML_STRING_PREFIX) {
		u32 k = 0;

		p++;
		while (p + k < len && aml[p + k] != 0)
			k++;
		if (p + k >= len)
			return false; /* no terminating NUL inside the table */
		*next = p + k + 1;
		if (k != want->len)
			return false;
		for (u32 i = 0; i < k; i++)
			if (aml[p + i] != (u8)want->id[i])
				return false;
		return true;
	}
	if (aml[p] == AML_DWORD_PREFIX) {
		if (len - p < 5)
			return false;
		*next = p + 5;
		return want->has_eisa && rd_le(aml + p + 1, 4) == want->eisa;
	}
	if (aml[p] != AML_PACKAGE_OP || !packages)
		return false;

	u32 start = ++p, pkg;

	if (!read_pkglen(aml, len, &p, &pkg) || pkg > len - start || p >= start + pkg)
		return false;

	u32 end = start + pkg, count = aml[p++];
	bool match = false;

	for (u32 e = 0; e < count && p < end; e++) {
		u32 after = p; /* stays p if the element is no ID: the walk stops */

		if (id_object(aml, end, p, want, false, &after))
			match = true;
		else if (after <= p)
			break;
		p = after;
	}
	*next = end;
	return match;
}

static bool device_around(const u8 *aml, u32 len, u32 i, u32 *start, u32 *end);

/* The _CRS of the device whose body is [start, end): its own, not a nested device's. */
static bool device_crs(const u8 *aml, u32 len, u32 start, u32 end, struct aml_mmio_device *d)
{
	for (u32 j = start; j < end; j++) {
		u32 s, e;

		if (name_at(aml, len, j, "_CRS") && device_around(aml, len, j, &s, &e) &&
		    s == start)
			return read_crs(aml, end, j, d); /* never past the device's end */
	}
	return false;
}

/*
 * The device's own Name (_CCA, constant) (ACPI 6.5, 6.2.17: 1 if its DMA is
 * cache-coherent, 0 if not), recorded in *d; a _CCA computed by a method, or a
 * nested device's, is not taken.
 */
static void device_cca(const u8 *aml, u32 start, u32 end, struct aml_mmio_device *d)
{
	for (u32 j = start; j < end; j++) {
		u32 s, e, at = j + 5, v;

		if (name_at(aml, end, j, "_CCA") && device_around(aml, end, j, &s, &e) &&
		    s == start && read_int(aml, end, &at, &v) && v <= 1) {
			d->has_cca = true;
			d->coherent = v == 1;
			return;
		}
	}
}

int aml_find_mmio_devices(const u8 *aml, u32 len, const char *hid, struct aml_mmio_device *out,
			  int max)
{
	struct want_id want = {.id = hid};
	int found = 0;
	u32 last_device = ~0u; /* body start of the device last taken */

	while (hid[want.len])
		want.len++;
	want.has_eisa = eisa_id(hid, want.len, &want.eisa);
	for (u32 i = 0; i + 5 < len; i++) {
		bool is_hid = name_at(aml, len, i, "_HID");
		u32 next = 0;

		if (!is_hid && !name_at(aml, len, i, "_CID"))
			continue;
		if (!id_object(aml, len, i + 5, &want, !is_hid, &next))
			continue;

		struct aml_mmio_device d;
		u32 start, end;

		if (device_around(aml, len, i, &start, &end)) {
			/* Inside a Device: its _CRS wherever it is in the body, and the device
			 * taken once even if both its _HID and its _CID match. */
			if (start == last_device)
				continue;
			last_device = start;
			if (device_crs(aml, len, start, end, &d)) {
				device_cca(aml, start, end, &d);
				if (found < max)
					out[found] = d;
				found++;
			}
			continue;
		}
		/* No Device around it: the first _CRS after it, before the next _HID. */
		u32 limit = len - i > CRS_SEARCH_WINDOW ? i + CRS_SEARCH_WINDOW : len;

		for (u32 j = next; j < limit; j++) {
			if (name_at(aml, len, j, "_HID"))
				break;
			if (name_at(aml, len, j, "_CRS")) {
				if (read_crs(aml, len, j, &d)) {
					if (found < max)
						out[found] = d;
					found++;
				}
				break;
			}
		}
	}
	return found;
}

/*
 * The Device whose body holds aml[i]: the innermost DeviceOp before i whose package
 * reaches past i. Its body is [*start, *end). False if i is in no device.
 */
static bool device_around(const u8 *aml, u32 len, u32 i, u32 *start, u32 *end)
{
	bool found = false;

	for (u32 k = 0; k + 2 < i; k++) {
		u32 p = k + 2, pkg;

		if (aml[k] != AML_EXT_OP || aml[k + 1] != AML_DEVICE_OP)
			continue;
		if (!read_pkglen(aml, len, &p, &pkg) || pkg > len - (k + 2) || k + 2 + pkg <= i)
			continue;
		/* Later matches are nested deeper (they start inside the earlier ones). */
		*start = p;
		*end = k + 2 + pkg;
		found = true;
	}
	return found;
}

/* Read one address space descriptor's memory window (b: after the 3-byte header). */
static bool read_window(u8 tag, const u8 *b, u32 n, struct aml_window *w)
{
	u32 f; /* field size: 2, 4 or 8 bytes */

	if (tag == RES_WORD_ADDR && n >= WORD_ADDR_LEN)
		f = 2;
	else if (tag == RES_DWORD_ADDR && n >= DWORD_ADDR_LEN)
		f = 4;
	else if (tag == RES_QWORD_ADDR && n >= QWORD_ADDR_LEN)
		f = 8;
	else
		return false;
	if (b[0] != ADDR_TYPE_MEMORY)
		return false;

	/* Granularity, minimum, maximum, translation offset, length; after 3 flag bytes. */
	const u8 *m = b + 3 + f;
	u64 min = rd_le(m, f > 4 ? 4 : f) | (f > 4 ? (u64)rd_le(m + 4, 4) << 32 : 0);
	u64 tra =
	    rd_le(m + 2 * f, f > 4 ? 4 : f) | (f > 4 ? (u64)rd_le(m + 2 * f + 4, 4) << 32 : 0);
	u64 size =
	    rd_le(m + 3 * f, f > 4 ? 4 : f) | (f > 4 ? (u64)rd_le(m + 3 * f + 4, 4) << 32 : 0);

	if (size == 0 || min + size < min)
		return false;
	*w = (struct aml_window){.base = min, .size = size, .translation = tra};
	return true;
}

/* The memory windows in the resource template of Name (_CRS, Buffer ...) at aml[at]. */
static int read_windows(const u8 *aml, u32 len, u32 at, struct aml_window *out, int max, int found)
{
	u32 p = at + 5, pkg, start, size;

	if (p >= len || aml[p] != AML_BUFFER_OP)
		return found;
	p++;
	start = p;
	if (!read_pkglen(aml, len, &p, &pkg) || pkg > len - start || !read_int(aml, len, &p, &size))
		return found;

	u32 end = start + pkg;

	if (size < end - p)
		end = p + size;
	while (p < end) {
		u8 tag = aml[p];

		if (!(tag & RES_LARGE)) {
			if (((tag >> 3) & 0xfu) == RES_SMALL_END)
				break;
			p += 1 + (tag & 7u);
			continue;
		}
		if (end - p < 3)
			break;

		u32 n = rd_le(aml + p + 1, 2);
		struct aml_window w;

		if (n > end - p - 3)
			break;
		if (read_window(tag, aml + p + 3, n, &w)) {
			if (found < max)
				out[found] = w;
			found++;
		}
		p += 3 + n;
	}
	return found;
}

static bool hid_is(const u8 *aml, u32 len, u32 i, const char *hid)
{
	u32 k = 0;

	if (i + 6 > len || aml[i + 5] != AML_STRING_PREFIX)
		return false;
	while (hid[k] && i + 6 + k < len && aml[i + 6 + k] == (u8)hid[k])
		k++;
	return !hid[k] && i + 6 + k < len && aml[i + 6 + k] == 0;
}

int aml_find_pci_windows(const u8 *aml, u32 len, struct aml_window *out, int max)
{
	int found = 0;

	for (u32 i = 0; i + 6 < len; i++) {
		u32 start, end;

		if (!name_at(aml, len, i, "_HID") ||
		    !(hid_is(aml, len, i, "PNP0A08") || hid_is(aml, len, i, "PNP0A03")) ||
		    !device_around(aml, len, i, &start, &end))
			continue;
		/* Its own _CRS: in its body, skipping the devices nested inside it. */
		for (u32 j = start; j < end; j++) {
			u32 p = j + 2, pkg;

			if (aml[j] == AML_EXT_OP && j + 1 < end && aml[j + 1] == AML_DEVICE_OP &&
			    read_pkglen(aml, len, &p, &pkg) && pkg <= end - (j + 2) && pkg > 0) {
				j += 1 + pkg; /* the loop's j++ lands after the nested device */
				continue;
			}
			if (name_at(aml, len, j, "_CRS")) {
				found = read_windows(aml, len, j, out, max, found);
				break;
			}
		}
	}
	return found;
}
