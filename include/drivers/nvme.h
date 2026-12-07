/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * NVMe SSDs (drivers/nvme/nvme.c) as read-only block devices: the first active namespace
 * of each controller.
 */

#ifndef OS001_DRIVERS_NVME_H
#define OS001_DRIVERS_NVME_H

#include "block.h"
#include "drivers/pci.h"
#include "types.h"

#ifndef __ASSEMBLY__

#define PCI_PROGIF_NVME 0x02 /* NVM Express (class 01.08.02) */

/* Characters kept of the controller's model number (Identify Controller bytes 24-63). */
#define NVME_MODEL_LEN 40

/* A submission queue and its completion queue, one page each (4.1). */
struct nvme_queue {
	u8 *sq, *cq;
	u32 id; /* 0: the admin queues; 1: the I/O queues */
	u32 sq_tail, cq_head, size;
	bool phase; /* the phase tag a new completion carries */
};

struct nvme_disk {
	struct block_dev blk; /* registered with the block layer by the caller */
	uptr regs;	      /* the controller's registers */
	u32 doorbell_stride;  /* bytes between doorbell registers */
	struct nvme_queue admin, io;
	u8 *data;	 /* page the controller writes into; copied out from there */
	u16 next_id;	 /* command identifier of the next command */
	bool failed;	 /* a command failed: the controller is not used again */
	u32 nsid;	 /* the namespace used */
	u64 sectors;	 /* its size in logical blocks */
	u32 sector_size; /* bytes per logical block */
	char name[8];	 /* "nvme0" ... */
	char model[NVME_MODEL_LEN + 1];
};

/*
 * Take over the NVMe controller pci (class 01.08.02): map its registers with map, turn on
 * memory decoding and bus mastering for it alone with its interrupt line off, reset it,
 * set up the admin queues, identify the controller and its first active namespace, and
 * create one I/O queue pair for reads. Returns 0 with d filled in (d->blk is ready to be
 * registered, named "nvme0"; the caller renumbers it), or -1 with a reason in *why.
 */
int nvme_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct nvme_disk *d,
	       const char **why);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_NVME_H */
