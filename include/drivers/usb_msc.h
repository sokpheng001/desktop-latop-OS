/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * USB mass storage, Bulk-Only Transport with SCSI commands (drivers/usb/msc.c): command
 * and status wrappers, and the answers to INQUIRY and READ CAPACITY. Free of any host
 * controller, so it is tested on the host (tests/usbmsc_test.c).
 */

#ifndef OS001_DRIVERS_USB_MSC_H
#define OS001_DRIVERS_USB_MSC_H

#include "types.h"

#ifndef __ASSEMBLY__

/* The mass storage interface: SCSI transparent command set over Bulk-Only Transport
 * (USB Mass Storage Class Specification Overview 1.4, 2 and 3). */
#define USB_CLASS_MSC	      8u
#define USB_MSC_SUBCLASS_SCSI 6u
#define USB_MSC_PROTOCOL_BOT  0x50u

#define USB_MSC_CBW_LEN 31u /* Command Block Wrapper (BOT 1.0, 5.1) */
#define USB_MSC_CSW_LEN 13u /* Command Status Wrapper (BOT 1.0, 5.2) */
#define USB_MSC_CDB_MAX 16u

/* CSW status (BOT 1.0, 5.2, table 5.3), and -1 for a CSW that is not valid. */
#define USB_MSC_PASSED	    0
#define USB_MSC_FAILED	    1
#define USB_MSC_PHASE_ERROR 2

/* SCSI commands used (SPC-4, SBC-3), and the bytes asked for. */
#define SCSI_TEST_UNIT_READY  0x00u
#define SCSI_REQUEST_SENSE    0x03u
#define SCSI_INQUIRY	      0x12u
#define SCSI_READ_CAPACITY_10 0x25u
#define SCSI_READ_10	      0x28u
#define SCSI_INQUIRY_LEN      36u
#define SCSI_SENSE_LEN	      18u
#define SCSI_CAPACITY_LEN     8u

/*
 * Write the CBW for a command: tag, data_len bytes to move (in: from the device), LUN 0,
 * the command block cdb of cdb_len bytes (1 to 16). Returns false for a bad cdb_len.
 */
bool usb_msc_cbw(u8 cbw[USB_MSC_CBW_LEN], u32 tag, u32 data_len, bool in, const u8 *cdb,
		 u32 cdb_len);

/*
 * Check a CSW of len bytes for the command with this tag that asked for data_len bytes
 * (BOT 1.0, 6.3): it must be 13 bytes with the signature and the tag, a known status and
 * a residue no larger than data_len. Returns its status, or -1.
 */
int usb_msc_csw(const u8 *csw, u32 len, u32 tag, u32 data_len);

/* What INQUIRY says (SPC-4, 6.4.2): only a connected direct-access block device (peripheral
 * qualifier 0, type 0) is used. Strings are printable ASCII without trailing spaces. */
struct usb_msc_inquiry {
	bool removable;
	char vendor[9], product[17];
};

/* Decode len bytes of INQUIRY data; false if too short or not a disk. */
bool usb_msc_inquiry(const u8 *data, u32 len, struct usb_msc_inquiry *out);

/*
 * Decode len bytes of READ CAPACITY (10) data (SBC-3, 5.15.2): the number of blocks and
 * their size. False if too short, if the block size is not 512, 1024, 2048 or 4096, or if
 * the device is too large for the 10-byte commands (its last block is 0xffffffff).
 */
bool usb_msc_capacity(const u8 *data, u32 len, u64 *blocks, u32 *block_size);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_USB_MSC_H */
