/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * NVMe SSDs (drivers/nvme/nvme.c): the controller is reset and identified, with the size
 * of its first namespace. Reading from it follows in the next step.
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

struct nvme_disk {
	struct block_dev blk; /* filled in by the reading step */
	uptr regs;	      /* the controller's registers */
	u32 doorbell_stride;  /* bytes between doorbell registers */
	u8 *asq;	      /* page: admin submission queue */
	u8 *acq;	      /* page: admin completion queue */
	u8 *data;	      /* page the controller writes identify data into */
	u32 sq_tail, cq_head, queue_size;
	bool phase;	 /* the phase tag a new completion carries */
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
 * set up the admin queues and identify the controller and its first active namespace.
 * Returns 0 with d filled in, or -1 (with a reason in *why) if it cannot be used.
 */
int nvme_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct nvme_disk *d,
	       const char **why);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_NVME_H */
