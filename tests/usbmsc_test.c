/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * Host test for USB mass storage (drivers/usb/msc.c) and the interface search it uses
 * (drivers/usb/desc.c): command and status wrappers, INQUIRY and READ CAPACITY answers,
 * and stick-like configurations, with every damaged or hostile answer refused.
 */

#include "drivers/usb.h"
#include "drivers/usb_msc.h"

int printf(const char *fmt, ...);

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		printf("usbmsc_test: FAILED: %s\n", what);
		failures++;
	}
}

static bool same(const u8 *a, const u8 *b, u32 n)
{
	for (u32 i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static bool text(const char *a, const char *b)
{
	for (; *a && *a == *b; a++, b++)
		;
	return *a == *b;
}

static void test_cbw(void)
{
	u8 cbw[USB_MSC_CBW_LEN];
	const u8 inquiry[6] = {SCSI_INQUIRY, 0, 0, 0, 36, 0};
	const u8 want[USB_MSC_CBW_LEN] = {'U',	'S',	      'B', 'C', 0x78, 0x56, 0x34,
					  0x12, 36,	      0,   0,	0,    0x80, 0,
					  6,	SCSI_INQUIRY, 0,   0,	0,    36,   0};

	check(usb_msc_cbw(cbw, 0x12345678, 36, true, inquiry, 6) && same(cbw, want, sizeof(want)),
	      "an INQUIRY CBW");
	const u8 tur[6] = {SCSI_TEST_UNIT_READY};

	check(usb_msc_cbw(cbw, 1, 0, true, tur, 6) && cbw[12] == 0 && cbw[8] == 0,
	      "no data: no direction flag");
	check(usb_msc_cbw(cbw, 1, 512, false, tur, 6) && cbw[12] == 0 && cbw[9] == 2,
	      "data out: no direction flag");
	check(!usb_msc_cbw(cbw, 1, 0, true, tur, 0), "an empty command block is refused");
	check(!usb_msc_cbw(cbw, 1, 0, true, tur, 17), "a 17-byte command block is refused");
	u8 big[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

	check(usb_msc_cbw(cbw, 1, 0, true, big, 16) && cbw[14] == 16 && cbw[30] == 16,
	      "a 16-byte command block fills the CBW");
}

static void test_csw(void)
{
	u8 csw[14] = {'U', 'S', 'B', 'S', 7, 0, 0, 0, 0, 0, 0, 0, 0, 0};

	check(usb_msc_csw(csw, 13, 7, 36) == USB_MSC_PASSED, "a CSW that passed");
	csw[12] = 1;
	check(usb_msc_csw(csw, 13, 7, 36) == USB_MSC_FAILED, "a CSW that failed");
	csw[12] = 2;
	check(usb_msc_csw(csw, 13, 7, 36) == USB_MSC_PHASE_ERROR, "a phase error");
	csw[12] = 3;
	check(usb_msc_csw(csw, 13, 7, 36) == -1, "an unknown status");
	csw[12] = 0;
	check(usb_msc_csw(csw, 12, 7, 36) == -1, "a 12-byte CSW");
	check(usb_msc_csw(csw, 14, 7, 36) == -1, "a 14-byte CSW");
	check(usb_msc_csw(csw, 13, 8, 36) == -1, "the tag of another command");
	csw[8] = 36;
	check(usb_msc_csw(csw, 13, 7, 36) == USB_MSC_PASSED, "a residue of all the data");
	csw[8] = 37;
	check(usb_msc_csw(csw, 13, 7, 36) == -1, "a residue larger than the data");
	csw[8] = 0;
	csw[11] = 0x80;
	check(usb_msc_csw(csw, 13, 7, 36) == -1, "a huge residue");
	csw[11] = 0;
	csw[3] = 'C';
	check(usb_msc_csw(csw, 13, 7, 36) == -1, "the CBW signature instead of the CSW one");
}

static void test_inquiry(void)
{
	u8 d[40] = {0x00, 0x80, 5,   2,	  31,  0,   0,	 0,   'Q', 'E', 'M', 'U',
		    ' ',  ' ',	' ', ' ', 'Q', 'E', 'M', 'U', ' ', 'H', 'A', 'R',
		    'D',  'D',	'I', 'S', 'K', ' ', ' ', ' ', '2', '.', '5', '+'};
	struct usb_msc_inquiry q;

	check(usb_msc_inquiry(d, 36, &q) && q.removable && text(q.vendor, "QEMU") &&
		  text(q.product, "QEMU HARDDISK"),
	      "a removable disk");
	check(!usb_msc_inquiry(d, 35, &q), "35 bytes of INQUIRY data");
	d[1] = 0;
	check(usb_msc_inquiry(d, 36, &q) && !q.removable, "a fixed disk");
	d[0] = 0x05;
	check(!usb_msc_inquiry(d, 36, &q), "a CD-ROM is not a disk");
	d[0] = 0x20;
	check(!usb_msc_inquiry(d, 36, &q), "a disk that is not connected");
	d[0] = 0x7f;
	check(!usb_msc_inquiry(d, 36, &q), "no device at all");
	d[0] = 0;
	d[9] = 0x1b;  /* escape */
	d[10] = 0xff; /* not ASCII */
	for (u32 i = 16; i < 32; i++)
		d[i] = ' ';
	check(usb_msc_inquiry(d, 36, &q) && text(q.vendor, "Q??U") && text(q.product, ""),
	      "control and non-ASCII bytes become '?', blank fields empty");
}

static void test_capacity(void)
{
	u8 d[8] = {0x00, 0x01, 0xff, 0xff, 0, 0, 2, 0};
	u64 blocks = 0;
	u32 size = 0;

	check(usb_msc_capacity(d, 8, &blocks, &size) && blocks == 0x20000 && size == 512,
	      "64 MiB of 512-byte blocks");
	check(!usb_msc_capacity(d, 7, &blocks, &size), "7 bytes of capacity data");
	d[6] = 0x10;
	check(usb_msc_capacity(d, 8, &blocks, &size) && size == 4096, "4096-byte blocks");
	d[7] = 1;
	check(!usb_msc_capacity(d, 8, &blocks, &size), "a block size of 4097");
	d[6] = 0;
	d[7] = 0;
	check(!usb_msc_capacity(d, 8, &blocks, &size), "a block size of 0");
	d[6] = 2;
	d[0] = d[1] = d[2] = d[3] = 0xff;
	check(!usb_msc_capacity(d, 8, &blocks, &size), "too large for READ CAPACITY (10)");
	d[0] = d[1] = d[2] = d[3] = 0;
	check(usb_msc_capacity(d, 8, &blocks, &size) && blocks == 1, "a single block");
	d[0] = 0xff;
	d[1] = d[2] = 0xff;
	d[3] = 0xfe;
	check(usb_msc_capacity(d, 8, &blocks, &size) && blocks == 0xffffffffull,
	      "the largest size counts without overflow");
}

/* A stick: configuration, mass storage interface, bulk IN 0x81 and OUT 0x02 of 512. */
static const u8 stick[] = {
    9, 2, 32,	0, 1, 1, 0, 0x80, 50, /* configuration 1, 32 bytes */
    9, 4, 0,	0, 2, 8, 6, 0x50, 0,  /* interface 0: mass storage, SCSI, BOT */
    7, 5, 0x81, 2, 0, 2, 0,	      /* bulk IN 1, 512 bytes */
    7, 5, 0x02, 2, 0, 2, 0,	      /* bulk OUT 2, 512 bytes */
};

static int find(const u8 *c, u32 n, struct usb_iface *i)
{
	return usb_find_interface(c, n, USB_CLASS_MSC, USB_MSC_SUBCLASS_SCSI, USB_MSC_PROTOCOL_BOT,
				  USB_NEED_BULK_IN | USB_NEED_BULK_OUT, i);
}

static void test_find(void)
{
	struct usb_iface i;
	u8 c[64];

	check(find(stick, sizeof(stick), &i) == 0 && i.config_value == 1 && i.number == 0 &&
		  i.bulk_in.address == 0x81 && i.bulk_in.max_packet == 512 &&
		  i.bulk_out.address == 0x02 && i.bulk_out.max_packet == 512,
	      "a stick's interface and bulk endpoints");
	bool all = true;

	for (u32 n = 0; n < sizeof(stick); n++)
		all &= find(stick, n, &i) != 0;
	check(all, "no truncated stick configuration is accepted");

	for (u32 k = 0; k < sizeof(stick); k++)
		c[k] = stick[k];
	c[27] = 0x82; /* both endpoints IN */
	check(find(c, sizeof(stick), &i) != 0, "a stick without a bulk OUT endpoint");
	c[27] = 0x02;
	c[28] = 3; /* the OUT endpoint is an interrupt one */
	check(find(c, sizeof(stick), &i) != 0, "an interrupt endpoint is not bulk");
	c[28] = 2;
	c[16] = 0x62; /* the UAS protocol, not BOT */
	check(find(c, sizeof(stick), &i) != 0, "another transport protocol");
	c[16] = 0x50;
	c[14] = 2; /* not SCSI */
	check(find(c, sizeof(stick), &i) != 0, "another command set");

	/* Two bulk IN endpoints before the OUT one: the first is used. */
	const u8 two_in[] = {
	    9,	  2, 39, 0, 1, 1, 0, 0x80, 50, 9,  4, 0, 0, 3, 8,    6, 0x50, 0, 7, 5,
	    0x81, 2, 0,	 2, 0, 7, 5, 0x83, 2,  64, 0, 0, 7, 5, 0x02, 2, 0,    2, 0,
	};

	check(find(two_in, sizeof(two_in), &i) == 0 && i.bulk_in.address == 0x81 &&
		  i.bulk_in.max_packet == 512,
	      "the first endpoint of each kind is used");

	/* Endpoints of another interface must not count: a HID interface holding a bulk OUT
	 * endpoint, then a mass storage interface with only bulk IN. */
	const u8 split[] = {
	    9, 2, 41, 0, 1, 1, 0, 0x80, 50, 9, 4, 0,	0, 1, 3, 0,    0, 0, 7, 5, 0x02,
	    2, 0, 2,  0, 9, 4, 1, 0,	1,  8, 6, 0x50, 0, 7, 5, 0x81, 2, 0, 2, 0,
	};

	check(find(split, sizeof(split), &i) != 0, "endpoints of another interface do not count");
	/* An alternate setting of the right kind first, then setting 0: setting 0 is used. */
	const u8 alt[] = {
	    9, 2,    55, 0, 1, 1,    0, 0x80, 50,   9, 4, 0, 1,	   2, 8,  6, 0x50, 0, 7,
	    5, 0x83, 2,	 0, 2, 0,    7, 5,    0x04, 2, 0, 2, 0,	   9, 4,  1, 0,	   2, 8,
	    6, 0x50, 0,	 7, 5, 0x81, 2, 64,   0,    0, 7, 5, 0x02, 2, 64, 0, 0,
	};

	check(find(alt, sizeof(alt), &i) == 0 && i.number == 1 && i.bulk_in.address == 0x81 &&
		  i.bulk_out.address == 0x02 && i.bulk_in.max_packet == 64,
	      "alternate settings are skipped");
}

int main(void)
{
	test_cbw();
	test_csw();
	test_inquiry();
	test_capacity();
	test_find();
	if (failures) {
		printf("usbmsc_test: %d failures\n", failures);
		return 1;
	}
	printf("usbmsc_test: all passed\n");
	return 0;
}
