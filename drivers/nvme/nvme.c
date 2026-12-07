/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * NVMe driver, written from the NVM Express Base Specification 2.0 (section numbers
 * below) and the NVM Command Set Specification 1.0 for the namespace data. This step
 * resets the controller, sets up the admin queue pair and identifies the controller and
 * its first active namespace. One command at a time, polled: no interrupts.
 *
 * As with AHCI, there is no IOMMU yet to limit the controller's own memory accesses
 * (DMA), so it is only ever given three pages: the admin submission queue, the admin
 * completion queue and one page for the data it returns. Everything it returns is checked
 * (the command identifier and status of each completion, the identify data), every wait
 * has a time limit, and a controller whose command fails is not used again.
 */

#include "drivers/nvme.h"
#include "hal.h"
#include "lib/string.h"
#include "mmio.h"
#include "pmm.h"

/* PCI configuration registers (PCI Local Bus Specification 3.0, 6.2). */
#define PCI_COMMAND		 0x04
#define PCI_COMMAND_MEMORY	 (1u << 1)
#define PCI_COMMAND_BUS_MASTER	 (1u << 2)
#define PCI_COMMAND_INTX_DISABLE (1u << 10)
#define PCI_BAR0		 0x10 /* MLBAR, with MUBAR at 0x14 (NVMe 2.0, 3.8.1) */
#define BAR_MEM_TYPE_MASK	 0x6u
#define BAR_MEM_TYPE_64		 0x4u
#define BAR_ADDR_MASK		 (~(u64)0xf)

/* Controller registers (3.1.4). */
#define REG_CAP	     0x00 /* capabilities, 64 bits */
#define REG_VS	     0x08
#define REG_INTMS    0x0c
#define REG_CC	     0x14
#define REG_CSTS     0x1c
#define REG_AQA	     0x24
#define REG_ASQ	     0x28 /* 64 bits */
#define REG_ACQ	     0x30 /* 64 bits */
#define REG_DOORBELL 0x1000
#define REGS_SIZE    0x1000u

/* CAP fields (3.1.4.1). */
#define CAP_MQES(c)   ((u32)((c) & 0xffff))	  /* largest queue, minus one */
#define CAP_TO(c)     ((u32)(((c) >> 24) & 0xff)) /* ready timeout in 500 ms units */
#define CAP_DSTRD(c)  ((u32)(((c) >> 32) & 0xf))  /* doorbell stride: 4 << DSTRD bytes */
#define CAP_CSS_NVM   (1ull << 37)		  /* the NVM command set */
#define CAP_MPSMIN(c) ((u32)(((c) >> 48) & 0xf))  /* smallest page: 2^(12 + MPSMIN) */

/* CC and CSTS (3.1.4.5, 3.1.4.6). */
#define CC_EN	   (1u << 0)
#define CC_CSS_NVM (0u << 4)
#define CC_MPS_4K  (0u << 7)
#define CC_AMS_RR  (0u << 11)
#define CC_IOSQES  (6u << 16) /* submission entries of 2^6 = 64 bytes */
#define CC_IOCQES  (4u << 20) /* completion entries of 2^4 = 16 bytes */
#define CSTS_RDY   (1u << 0)
#define CSTS_CFS   (1u << 1) /* controller fatal status */

/* Queues (4.1): 64-byte submission and 16-byte completion entries. */
#define SQE_SIZE      64u
#define CQE_SIZE      16u
#define ADMIN_ENTRIES 64u /* the admin queues hold this many entries (at most a page) */

/* Admin commands (5) and Identify (5.17). */
#define OP_IDENTIFY	 0x06u
#define CNS_NAMESPACE	 0x00u
#define CNS_CONTROLLER	 0x01u
#define CNS_ACTIVE_NSIDS 0x02u
#define ID_CTRL_MODEL	 24  /* model number, 40 ASCII characters */
#define ID_CTRL_NN	 516 /* number of namespaces, 32 bits */
#define ID_NS_NSZE	 0   /* namespace size in logical blocks, 64 bits */
#define ID_NS_NLBAF	 25  /* number of LBA formats, minus one */
#define ID_NS_FLBAS	 26  /* the format in use: bits 3:0, and 6:5 above them */
#define ID_NS_LBAF	 128 /* LBA formats, 4 bytes each */
#define LBAF_MAX	 64
#define LBADS_MIN	 9  /* 512-byte blocks */
#define LBADS_MAX	 12 /* 4096-byte blocks */

/* Time limits: the controller's own (CAP.TO), capped; one command. */
#define READY_MS_MAX 30000u
#define COMMAND_MS   5000u

static u32 rd(const struct nvme_disk *d, u32 reg)
{
	return mmio_read32(d->regs + reg);
}

static void wr(const struct nvme_disk *d, u32 reg, u32 v)
{
	mmio_write32(d->regs + reg, v);
}

/* 64-bit registers as two 32-bit accesses, low half first (3.1.2). */
static u64 rd64(const struct nvme_disk *d, u32 reg)
{
	u64 lo = rd(d, reg);

	return lo | (u64)rd(d, reg + 4) << 32;
}

static void wr64(const struct nvme_disk *d, u32 reg, u64 v)
{
	wr(d, reg, (u32)v);
	wr(d, reg + 4, (u32)(v >> 32));
}

static u32 le32(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u64 le64(const u8 *p)
{
	return le32(p) | (u64)le32(p + 4) << 32;
}

/* Wait until (CSTS & mask) == want, giving up early on a fatal status. */
static bool wait_status(const struct nvme_disk *d, u32 mask, u32 want, u32 ms)
{
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * ms;

	for (;;) {
		u32 s = rd(d, REG_CSTS);

		if (s == 0xffffffffu || (s & CSTS_CFS))
			return false; /* gone from the bus, or failed */
		if ((s & mask) == want)
			return true;
		if (hal_counter() - start > limit)
			return false;
	}
}

/*
 * Run one admin command (cdw10 for its command dword 10) that has the controller write
 * one page into d->data; wait for its completion and check it. On any failure the
 * controller is marked failed and not used again.
 */
static bool admin(struct nvme_disk *d, u8 opcode, u32 nsid, u32 cdw10)
{
	u8 *sqe = d->asq + d->sq_tail * SQE_SIZE;
	u64 data = (u64)(uptr)d->data;
	u16 id = d->next_id++;

	if (d->failed)
		return false;
	memset(sqe, 0, SQE_SIZE);
	memset(d->data, 0, PMM_PAGE_SIZE);
	/* dword 0: opcode, PRP data transfer (PSDT 0), command identifier (4.2) */
	*(u32 *)(sqe + 0) = opcode | (u32)id << 16;
	*(u32 *)(sqe + 4) = nsid;
	*(u64 *)(sqe + 24) = data; /* PRP entry 1: the page, 4 KiB aligned */
	*(u32 *)(sqe + 40) = cdw10;

	d->sq_tail = (d->sq_tail + 1) % d->queue_size;
	mmio_barrier();
	wr(d, REG_DOORBELL, d->sq_tail); /* admin submission queue tail */

	const u8 *cqe = d->acq + d->cq_head * CQE_SIZE;
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * COMMAND_MS;
	u32 dw3;

	/* A new completion has the expected phase tag (4.6). */
	while ((((dw3 = mmio_read32((uptr)(cqe + 12))) >> 16) & 1u) != d->phase) {
		if (hal_counter() - start > limit) {
			d->failed = true;
			return false;
		}
	}
	mmio_barrier();
	d->cq_head = (d->cq_head + 1) % d->queue_size;
	if (d->cq_head == 0)
		d->phase = !d->phase;
	wr(d, REG_DOORBELL + d->doorbell_stride, d->cq_head); /* admin completion queue head */

	/* The completion must be for this command, with status 0 (4.6.1). */
	if ((dw3 & 0xffffu) != id || (dw3 >> 17) != 0) {
		d->failed = true;
		return false;
	}
	return true;
}

/* Identify Controller (CNS 01h): the model number and the number of namespaces. */
static bool identify_controller(struct nvme_disk *d, u32 *namespaces)
{
	if (!admin(d, OP_IDENTIFY, 0, CNS_CONTROLLER))
		return false;

	const u8 *id = d->data;
	u32 n = 0;

	/* Only printable ASCII is kept (the device's data is untrusted); trailing spaces
	 * are dropped. */
	for (u32 i = 0; i < NVME_MODEL_LEN; i++) {
		u8 c = id[ID_CTRL_MODEL + i];

		d->model[n++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
	}
	while (n > 0 && d->model[n - 1] == ' ')
		n--;
	d->model[n] = '\0';
	*namespaces = le32(id + ID_CTRL_NN);
	return *namespaces != 0;
}

/* The first active namespace (CNS 02h) and its size and block size (CNS 00h). */
static bool identify_namespace(struct nvme_disk *d, u32 namespaces, const char **why)
{
	*why = "no active namespace";
	if (!admin(d, OP_IDENTIFY, 0, CNS_ACTIVE_NSIDS))
		return false;
	d->nsid = le32(d->data);
	if (d->nsid == 0 || d->nsid > namespaces)
		return false;

	*why = "namespace not identified";
	if (!admin(d, OP_IDENTIFY, d->nsid, CNS_NAMESPACE))
		return false;

	const u8 *ns = d->data;
	u32 formats = (u32)ns[ID_NS_NLBAF] + 1;
	u32 index = (ns[ID_NS_FLBAS] & 0xfu) | ((u32)(ns[ID_NS_FLBAS] >> 5) & 3u) << 4;

	d->sectors = le64(ns + ID_NS_NSZE);
	*why = "namespace data out of range";
	if (formats > LBAF_MAX || index >= formats || d->sectors == 0)
		return false;

	u32 lbaf = le32(ns + ID_NS_LBAF + index * 4);
	u32 lbads = (lbaf >> 16) & 0xffu;

	*why = "unsupported block format";
	if ((lbaf & 0xffffu) != 0 || lbads < LBADS_MIN || lbads > LBADS_MAX)
		return false; /* metadata with each block, or a block size we do not handle */
	d->sector_size = 1u << lbads;
	if (d->sectors > ~(u64)0 / d->sector_size)
		return false;
	return true;
}

/* Give back the pages of a controller that cannot be used, after disabling it so it
 * stops using them. */
static int release(struct nvme_disk *d, bool started)
{
	if (started) {
		wr(d, REG_CC, 0);
		if (!wait_status(d, CSTS_RDY, 0, READY_MS_MAX))
			return -1; /* still running: its pages are never handed out again */
	}
	if (d->asq)
		pmm_free_page((uptr)d->asq);
	if (d->acq)
		pmm_free_page((uptr)d->acq);
	if (d->data)
		pmm_free_page((uptr)d->data);
	d->asq = d->acq = d->data = NULL;
	return -1;
}

int nvme_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct nvme_disk *d,
	       const char **why)
{
	u32 bar = pci_read32(pci, PCI_BAR0);
	u64 base = bar & BAR_ADDR_MASK;

	*d = (struct nvme_disk){0};
	*why = "registers cannot be mapped";
	/* A memory BAR (bit 0 clear); 64-bit ones take the next BAR as the high half. */
	if (bar & 1u)
		return -1;
	if ((bar & BAR_MEM_TYPE_MASK) == BAR_MEM_TYPE_64)
		base |= (u64)pci_read32(pci, PCI_BAR0 + 4) << 32;
	if (base == 0 || !map(base, REGS_SIZE))
		return -1;
	d->regs = (uptr)base;

	/* Memory decoding and bus mastering for this device only; its INTx line off. */
	u32 cmd = pci_read32(pci, PCI_COMMAND) & 0xffffu;

	pci_write32(pci, PCI_COMMAND,
		    cmd | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER | PCI_COMMAND_INTX_DISABLE);

	u64 cap = rd64(d, REG_CAP);
	u32 ready_ms = CAP_TO(cap) * 500u;

	*why = "controller not supported";
	if (cap == ~(u64)0 || !(cap & CAP_CSS_NVM) || CAP_MPSMIN(cap) != 0)
		return -1; /* gone, no NVM command set, or no 4 KiB pages */
	if (ready_ms == 0 || ready_ms > READY_MS_MAX)
		ready_ms = READY_MS_MAX;
	d->doorbell_stride = 4u << CAP_DSTRD(cap);
	/* The doorbells of the admin queues (and, later, one I/O queue pair). */
	*why = "registers cannot be mapped";
	if (!map(base + REG_DOORBELL, 4 * d->doorbell_stride))
		return -1;
	d->queue_size = CAP_MQES(cap) + 1 < ADMIN_ENTRIES ? CAP_MQES(cap) + 1 : ADMIN_ENTRIES;
	*why = "controller not supported";
	if (d->queue_size < 2)
		return -1;

	/* Reset (3.5.2): wait for a running controller to be ready, then disable it. */
	*why = "controller did not reset";
	if (rd(d, REG_CC) & CC_EN)
		wait_status(d, CSTS_RDY, CSTS_RDY, ready_ms);
	wr(d, REG_CC, 0);
	if (!wait_status(d, CSTS_RDY, 0, ready_ms))
		return -1;

	*why = "out of memory";
	d->asq = (u8 *)pmm_alloc_page();
	d->acq = (u8 *)pmm_alloc_page();
	d->data = (u8 *)pmm_alloc_page();
	if (!d->asq || !d->acq || !d->data)
		return release(d, false);
	memset(d->asq, 0, PMM_PAGE_SIZE);
	memset(d->acq, 0, PMM_PAGE_SIZE);
	d->phase = true; /* the queue's memory is zeroed: new entries carry phase 1 */

	/* Admin queues (3.5.1): sizes (minus one), addresses; interrupts masked; enable. */
	wr(d, REG_AQA, (d->queue_size - 1) << 16 | (d->queue_size - 1));
	wr64(d, REG_ASQ, (u64)(uptr)d->asq);
	wr64(d, REG_ACQ, (u64)(uptr)d->acq);
	wr(d, REG_INTMS, 0xffffffffu);
	wr(d, REG_CC, CC_EN | CC_CSS_NVM | CC_MPS_4K | CC_AMS_RR | CC_IOSQES | CC_IOCQES);
	*why = "controller did not start";
	if (!wait_status(d, CSTS_RDY, CSTS_RDY, ready_ms))
		return release(d, true);

	u32 namespaces;

	*why = "controller not identified";
	if (!identify_controller(d, &namespaces) || !identify_namespace(d, namespaces, why))
		return release(d, true);
	memcpy(d->name, "nvme0", 6);
	return 0;
}
