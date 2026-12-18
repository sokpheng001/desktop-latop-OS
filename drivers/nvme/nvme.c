/*
 * Project: Wyrm OS
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * NVMe driver, read-only, written from the NVM Express Base Specification 2.0 (section
 * numbers below) and the NVM Command Set Specification 1.0 (the namespace data and the
 * Read command). It resets the controller, sets up the admin queue pair, identifies the
 * controller and its first active namespace, and creates one I/O queue pair for reads.
 * One command at a time, polled: no interrupts.
 *
 * As with AHCI, there is no IOMMU yet to limit the controller's own memory accesses
 * (DMA), so it is only ever given five pages: the two admin queues, the two I/O queues
 * and one page for the data it returns (a bounce page: reads land there and are copied
 * to the caller, whose buffers the controller never sees). Everything it returns is checked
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
#define QUEUE_ENTRIES 64u /* each queue holds this many entries (at most a page) */

/* Admin commands (5): creating I/O queues (5.4, 5.5) and Identify (5.17); the NVM
 * command set's Read (NVM Command Set 1.0, 3.2.4), whose block count is 0-based. */
#define OP_CREATE_SQ	 0x01u
#define OP_CREATE_CQ	 0x05u
#define OP_READ		 0x02u
#define QUEUE_CONTIGUOUS (1u << 0) /* CDW11 PC: the queue is one block of memory */
#define IO_QUEUE_ID	 1u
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

/* The doorbell registers of queue pair q (3.1.4.21 and 3.1.4.22). */
static void ring_sq(const struct nvme_disk *d, const struct nvme_queue *q)
{
	wr(d, REG_DOORBELL + (2 * q->id) * d->doorbell_stride, q->sq_tail);
}

static void ring_cq(const struct nvme_disk *d, const struct nvme_queue *q)
{
	wr(d, REG_DOORBELL + (2 * q->id + 1) * d->doorbell_stride, q->cq_head);
}

/*
 * Run one command on queue q: opcode for namespace nsid with the page prp1 as PRP entry
 * 1 and command dwords 10 to 12. The data page is cleared first, so nothing old is
 * mistaken for the controller's answer. Wait for the completion and check that it is for
 * this command and succeeded. On any failure the controller is marked failed and not
 * used again.
 */
static bool command(struct nvme_disk *d, struct nvme_queue *q, u8 opcode, u32 nsid, u64 prp1,
		    u32 cdw10, u32 cdw11, u32 cdw12)
{
	u8 *sqe = q->sq + q->sq_tail * SQE_SIZE;
	u16 id = d->next_id++;

	if (d->failed)
		return false;
	memset(sqe, 0, SQE_SIZE);
	memset(d->data, 0, PMM_PAGE_SIZE);
	/* dword 0: opcode, PRP data transfer (PSDT 0), command identifier (4.2) */
	*(u32 *)(sqe + 0) = opcode | (u32)id << 16;
	*(u32 *)(sqe + 4) = nsid;
	*(u64 *)(sqe + 24) = prp1;
	*(u32 *)(sqe + 40) = cdw10;
	*(u32 *)(sqe + 44) = cdw11;
	*(u32 *)(sqe + 48) = cdw12;

	q->sq_tail = (q->sq_tail + 1) % q->size;
	mmio_barrier();
	ring_sq(d, q);

	const u8 *cqe = q->cq + q->cq_head * CQE_SIZE;
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * COMMAND_MS;
	u32 dw3;

	/* A new completion has the expected phase tag (4.6). */
	while ((((dw3 = mmio_read32((uptr)(cqe + 12))) >> 16) & 1u) != q->phase) {
		if (hal_counter() - start > limit) {
			d->failed = true;
			return false;
		}
	}
	mmio_barrier();
	q->cq_head = (q->cq_head + 1) % q->size;
	if (q->cq_head == 0)
		q->phase = !q->phase;
	ring_cq(d, q);

	/* The completion must be for this command, with status 0 (4.6.1). */
	if ((dw3 & 0xffffu) != id || (dw3 >> 17) != 0) {
		d->failed = true;
		return false;
	}
	return true;
}

/* An admin command that may return one page of data into d->data. */
static bool admin(struct nvme_disk *d, u8 opcode, u32 nsid, u32 cdw10)
{
	return command(d, &d->admin, opcode, nsid, (u64)(uptr)d->data, cdw10, 0, 0);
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

/* Create the I/O completion queue, then the submission queue that posts to it (3.5.1,
 * 5.4, 5.5): queue id 1, physically contiguous, no interrupts. */
static bool create_io_queues(struct nvme_disk *d)
{
	struct nvme_queue *q = &d->io;
	u32 size_id = (q->size - 1) << 16 | IO_QUEUE_ID;

	return command(d, &d->admin, OP_CREATE_CQ, 0, (u64)(uptr)q->cq, size_id, QUEUE_CONTIGUOUS,
		       0) &&
	       command(d, &d->admin, OP_CREATE_SQ, 0, (u64)(uptr)q->sq, size_id,
		       IO_QUEUE_ID << 16 | QUEUE_CONTIGUOUS, 0);
}

/* Read count blocks from sector into buf, one page at a time through the data page. */
static int nvme_read(void *ctx, u64 sector, void *buf, u32 count)
{
	struct nvme_disk *d = ctx;
	u8 *out = buf;
	u32 per = PMM_PAGE_SIZE / d->sector_size;

	/* The block layer checks the range too; the driver does not rely on it. */
	if (d->failed || count == 0 || sector >= d->sectors || count > d->sectors - sector)
		return -1;
	while (count > 0) {
		u32 n = count < per ? count : per;

		if (!command(d, &d->io, OP_READ, d->nsid, (u64)(uptr)d->data, (u32)sector,
			     (u32)(sector >> 32), n - 1))
			return -1;
		memcpy(out, d->data, (usize)n * d->sector_size);
		out += (usize)n * d->sector_size;
		sector += n;
		count -= n;
	}
	return 0;
}

static int nvme_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	(void)ctx;
	(void)sector;
	(void)buf;
	(void)count;
	return -1; /* read-only */
}

static void free_page(u8 **p)
{
	if (*p)
		pmm_free_page((uptr)*p);
	*p = NULL;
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
	free_page(&d->admin.sq);
	free_page(&d->admin.cq);
	free_page(&d->io.sq);
	free_page(&d->io.cq);
	free_page(&d->data);
	return -1;
}

/* A queue pair's two pages, cleared: new completions then carry phase tag 1 (4.6). */
static bool queue_alloc(struct nvme_queue *q, u32 id, u32 size)
{
	q->sq = (u8 *)pmm_alloc_page();
	q->cq = (u8 *)pmm_alloc_page();
	if (!q->sq || !q->cq)
		return false;
	memset(q->sq, 0, PMM_PAGE_SIZE);
	memset(q->cq, 0, PMM_PAGE_SIZE);
	q->id = id;
	q->size = size;
	q->sq_tail = q->cq_head = 0;
	q->phase = true;
	return true;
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
	u32 size = CAP_MQES(cap) + 1 < QUEUE_ENTRIES ? CAP_MQES(cap) + 1 : QUEUE_ENTRIES;

	*why = "controller not supported";
	if (cap == ~(u64)0 || !(cap & CAP_CSS_NVM) || CAP_MPSMIN(cap) != 0 || size < 2)
		return -1; /* gone, no NVM command set, no 4 KiB pages, or no usable queue */
	if (ready_ms == 0 || ready_ms > READY_MS_MAX)
		ready_ms = READY_MS_MAX;
	d->doorbell_stride = 4u << CAP_DSTRD(cap);
	/* The doorbells of the admin and the I/O queue pairs. */
	*why = "registers cannot be mapped";
	if (!map(base + REG_DOORBELL, 4 * d->doorbell_stride))
		return -1;

	/* Reset (3.5.2): wait for a running controller to be ready, then disable it. */
	*why = "controller did not reset";
	if (rd(d, REG_CC) & CC_EN)
		wait_status(d, CSTS_RDY, CSTS_RDY, ready_ms);
	wr(d, REG_CC, 0);
	if (!wait_status(d, CSTS_RDY, 0, ready_ms))
		return -1;

	*why = "out of memory";
	d->data = (u8 *)pmm_alloc_page();
	if (!d->data || !queue_alloc(&d->admin, 0, size) || !queue_alloc(&d->io, IO_QUEUE_ID, size))
		return release(d, false);

	/* Admin queues (3.5.1): sizes (minus one), addresses; interrupts masked; enable. */
	wr(d, REG_AQA, (size - 1) << 16 | (size - 1));
	wr64(d, REG_ASQ, (u64)(uptr)d->admin.sq);
	wr64(d, REG_ACQ, (u64)(uptr)d->admin.cq);
	wr(d, REG_INTMS, 0xffffffffu);
	wr(d, REG_CC, CC_EN | CC_CSS_NVM | CC_MPS_4K | CC_AMS_RR | CC_IOSQES | CC_IOCQES);
	*why = "controller did not start";
	if (!wait_status(d, CSTS_RDY, CSTS_RDY, ready_ms))
		return release(d, true);

	u32 namespaces;

	*why = "controller not identified";
	if (!identify_controller(d, &namespaces) || !identify_namespace(d, namespaces, why))
		return release(d, true);
	*why = "I/O queues not created";
	if (!create_io_queues(d))
		return release(d, true);

	memcpy(d->name, "nvme0", 6);
	d->blk.name = d->name;
	d->blk.sectors = d->sectors;
	d->blk.sector_size = d->sector_size;
	d->blk.read_only = true;
	d->blk.ctx = d;
	d->blk.read = nvme_read;
	d->blk.write = nvme_write;
	return 0;
}
