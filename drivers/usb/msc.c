/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * USB mass storage, from the USB Mass Storage Class Bulk-Only Transport 1.0 (BOT) and the
 * SCSI Primary and Block Commands (SPC-4, SBC-3): every command goes out in a 31-byte
 * Command Block Wrapper, its data follows, and a 13-byte Command Status Wrapper ends it.
 * Everything the device sends is checked before use.
 */

#include "drivers/usb_msc.h"

#define CBW_SIGNATURE	 0x43425355u /* "USBC" */
#define CSW_SIGNATURE	 0x53425355u /* "USBS" */
#define CBW_FLAG_IN	 0x80u
#define INQ_TYPE(b)	 ((b) & 0x1fu)
#define INQ_QUALIFIER(b) ((b) >> 5)
#define INQ_DIRECT	 0u /* direct-access block device */
#define INQ_RMB		 0x80u
#define INQ_VENDOR	 8u
#define INQ_PRODUCT	 16u
#define LAST_LBA_TOO_BIG 0xffffffffu

static void put32le(u8 *p, u32 v)
{
	p[0] = (u8)v;
	p[1] = (u8)(v >> 8);
	p[2] = (u8)(v >> 16);
	p[3] = (u8)(v >> 24);
}

static u32 get32le(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u32 get32be(const u8 *p)
{
	return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | (u32)p[3];
}

bool usb_msc_cbw(u8 cbw[USB_MSC_CBW_LEN], u32 tag, u32 data_len, bool in, const u8 *cdb,
		 u32 cdb_len)
{
	if (cdb_len == 0 || cdb_len > USB_MSC_CDB_MAX)
		return false;
	for (u32 i = 0; i < USB_MSC_CBW_LEN; i++)
		cbw[i] = 0;
	put32le(cbw, CBW_SIGNATURE);
	put32le(cbw + 4, tag);
	put32le(cbw + 8, data_len);
	cbw[12] = data_len && in ? CBW_FLAG_IN : 0; /* direction matters only with data */
	cbw[13] = 0;				    /* LUN 0 */
	cbw[14] = (u8)cdb_len;
	for (u32 i = 0; i < cdb_len; i++)
		cbw[15 + i] = cdb[i];
	return true;
}

int usb_msc_csw(const u8 *csw, u32 len, u32 tag, u32 data_len)
{
	if (len != USB_MSC_CSW_LEN || get32le(csw) != CSW_SIGNATURE || get32le(csw + 4) != tag ||
	    csw[12] > USB_MSC_PHASE_ERROR || get32le(csw + 8) > data_len)
		return -1;
	return csw[12];
}

/* Copy a fixed-width string field: printable ASCII kept, anything else '?', trailing
 * spaces dropped. */
static void field(char *out, const u8 *in, u32 n)
{
	u32 end = 0;

	for (u32 i = 0; i < n; i++) {
		out[i] = in[i] >= 0x20 && in[i] <= 0x7e ? (char)in[i] : '?';
		if (in[i] != ' ')
			end = i + 1;
	}
	out[end] = '\0';
}

bool usb_msc_inquiry(const u8 *data, u32 len, struct usb_msc_inquiry *out)
{
	if (len < SCSI_INQUIRY_LEN || INQ_QUALIFIER(data[0]) != 0 ||
	    INQ_TYPE(data[0]) != INQ_DIRECT)
		return false;
	out->removable = data[1] & INQ_RMB;
	field(out->vendor, data + INQ_VENDOR, sizeof(out->vendor) - 1);
	field(out->product, data + INQ_PRODUCT, sizeof(out->product) - 1);
	return true;
}

bool usb_msc_capacity(const u8 *data, u32 len, u64 *blocks, u32 *block_size)
{
	if (len < SCSI_CAPACITY_LEN)
		return false;
	u32 last = get32be(data), size = get32be(data + 4);

	if (last == LAST_LBA_TOO_BIG ||
	    (size != 512 && size != 1024 && size != 2048 && size != 4096))
		return false;
	*blocks = (u64)last + 1;
	*block_size = size;
	return true;
}
