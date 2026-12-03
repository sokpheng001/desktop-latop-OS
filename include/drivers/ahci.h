/*
 * Project: OS-001
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * AHCI (SATA) disks as read-only block devices (drivers/ahci/ahci.c).
 */

#ifndef OS001_DRIVERS_AHCI_H
#define OS001_DRIVERS_AHCI_H

#include "block.h"
#include "drivers/pci.h"
#include "types.h"

#ifndef __ASSEMBLY__

/* Characters kept of a disk's model name (IDENTIFY DEVICE words 27-46). */
#define AHCI_MODEL_LEN 40

struct ahci_disk {
	struct block_dev blk; /* registered with the block layer by the caller */
	uptr port;	      /* the port's registers */
	u8 *mem;	      /* page: command list, received FISes, command table */
	u8 *bounce;	      /* page the device reads into; copied out from there */
	bool failed;	      /* a command failed: the port is not used again */
	bool dma64;	      /* the controller can reach memory above 4 GiB */
	char name[8];	      /* "ahci0" ... */
	char model[AHCI_MODEL_LEN + 1];
};

/*
 * Take over the AHCI controller pci (class 01.06.01): map its registers with map, turn
 * on memory decoding and bus mastering for it alone, with its interrupt line off, and
 * set up every port that holds a SATA disk with 512-byte sectors. Fills at most max
 * disks in out and returns how many, or -1 if the controller cannot be used.
 */
int ahci_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct ahci_disk *out,
	       int max);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_AHCI_H */
