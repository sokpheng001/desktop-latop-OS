/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * virtio over PCI, the modern transport only, written from OASIS "Virtual I/O Device
 * (VIRTIO) Version 1.2", section 4.1 (section numbers below refer to it), and the PCI
 * Local Bus Specification 3.0 (capability list, BARs). The device describes where its
 * register blocks are with vendor-specific PCI capabilities; every one of them is checked
 * to lie inside its BAR before use. Requests then go through the shared block and input
 * code (drivers/virtio/virtio_blk.c, virtio_input.c); entropy devices and consoles
 * are driven here.
 */

#include "drivers/virtio_pci.h"
#include "../virtio/virtio_mmio.h"
#include "mmio.h"
#include "pmm.h"

/* PCI configuration space (PCI 3.0, 6.2, 6.7). */
#define PCI_COMMAND		 0x04
#define PCI_COMMAND_MEMORY	 (1u << 1)
#define PCI_COMMAND_BUS_MASTER	 (1u << 2)
#define PCI_COMMAND_INTX_DISABLE (1u << 10)
#define PCI_STATUS_CAP_LIST	 (1u << 20) /* in the dword at 0x04 */
#define PCI_CAP_PTR		 0x34
#define PCI_BAR0		 0x10
#define PCI_BARS		 6u
#define PCI_CAP_VENDOR		 0x09u
#define PCI_CAP_MAX		 48 /* most capabilities followed */
#define CAP_FIRST		 0x40u
#define CAP_LAST		 0xfcu
#define BAR_IO			 1u
#define BAR_TYPE_MASK		 0x6u
#define BAR_TYPE_64		 0x4u
#define BAR_ADDR_MASK		 (~(u64)0xf)
#define BAR_SIZE_MAX		 (1ull << 30)

/* Device IDs (4.1.2.1): modern 0x1040 + type; transitional block device 0x1001 (input
 * devices have no transitional ID). */
#define DEVICE_BLK_MODERN	0x1042u
#define DEVICE_INPUT_MODERN	(0x1040u + VIRTIO_ID_INPUT)
#define DEVICE_BLK_TRANSITIONAL 0x1001u
#define DEVICE_RNG_MODERN	(0x1040u + VIRTIO_ID_ENTROPY)
#define DEVICE_RNG_TRANSITIONAL 0x1005u
#define DEVICE_CON_MODERN	(0x1040u + VIRTIO_ID_CONSOLE)
#define DEVICE_CON_TRANSITIONAL 0x1003u

/* virtio PCI capability (4.1.4): cfg_type, bar, offset, length; notify adds a
 * multiplier. */
#define VCAP_TYPE	 3
#define VCAP_BAR	 4
#define VCAP_OFFSET	 8
#define VCAP_LENGTH	 12
#define VCAP_NOTIFY_MULT 16
#define VCAP_LEN_MIN	 16u
#define VCAP_NOTIFY_LEN	 20u
#define CFG_COMMON	 1u
#define CFG_NOTIFY	 2u
#define CFG_ISR		 3u
#define CFG_DEVICE	 4u
#define CFG_TYPES	 5u

/* Common configuration (4.1.4.3). */
#define COMMON_DFSELECT	    0
#define COMMON_DF	    4
#define COMMON_GFSELECT	    8
#define COMMON_GF	    12
#define COMMON_STATUS	    20
#define COMMON_GENERATION   21
#define COMMON_Q_SELECT	    22
#define COMMON_Q_SIZE	    24
#define COMMON_Q_ENABLE	    28
#define COMMON_Q_NOTIFY_OFF 30
#define COMMON_Q_DESC	    32
#define COMMON_Q_DRIVER	    40
#define COMMON_Q_DEVICE	    48
#define COMMON_LEN	    56u

/* Block device: read-only feature, capacity in its configuration (5.2.3, 5.2.4). */
#define VIRTIO_BLK_F_RO	  5u
#define BLK_CFG_CAPACITY  0
#define BLK_CFG_LEN	  8u
#define INPUT_CFG_LEN	  136u /* select, subsel, size, reserved, 128 data bytes (5.8.4) */
#define CONFIG_READ_TRIES 100
#define RESET_POLLS	  1000000u

/* Entropy device: one queue, "requestq" (5.4.2), no configuration (5.4.4); polls of the
 * used ring before the device is given up on (QEMU answers in far fewer). */
#define VIRTQ_RNG_REQUESTQ 0u
#define RNG_POLL_LIMIT	   100000000u

/* Console without the multiport feature: port 0's receive and transmit queues (5.3.2).
 * Receive buffers: VIRTQ_SIZE of CON_RX_BUF bytes after the rings; the transmit buffer
 * likewise. Polls of the used ring before the device is given up on. */
#define VIRTQ_CON_RECEIVEQ  0u
#define VIRTQ_CON_TRANSMITQ 1u
#define CON_RX_BUF	    64u
#define CON_POLL_LIMIT	    10000000u

struct region {
	uptr base; /* mapped address of the block */
	u32 length;
};

/* Where each register block lies, and the notify multiplier. */
struct layout {
	struct region r[CFG_TYPES + 1];
	u32 notify_mult;
};

bool virtio_pci_is_blk(const struct pci_dev *pci)
{
	return pci->vendor == PCI_VENDOR_VIRTIO &&
	       (pci->device == DEVICE_BLK_MODERN || pci->device == DEVICE_BLK_TRANSITIONAL);
}

bool virtio_pci_is_input(const struct pci_dev *pci)
{
	return pci->vendor == PCI_VENDOR_VIRTIO && pci->device == DEVICE_INPUT_MODERN;
}

bool virtio_pci_is_console(const struct pci_dev *pci)
{
	return pci->vendor == PCI_VENDOR_VIRTIO &&
	       (pci->device == DEVICE_CON_MODERN || pci->device == DEVICE_CON_TRANSITIONAL);
}

bool virtio_pci_is_rng(const struct pci_dev *pci)
{
	return pci->vendor == PCI_VENDOR_VIRTIO &&
	       (pci->device == DEVICE_RNG_MODERN || pci->device == DEVICE_RNG_TRANSITIONAL);
}

static u8 cfg8(const struct pci_dev *pci, u32 off)
{
	return (u8)(pci_read32(pci, off & ~3u) >> (8 * (off & 3u)));
}

static u32 cfg32(const struct pci_dev *pci, u32 off)
{
	return pci_read32(pci, off);
}

/* Address and size of memory BAR n (PCI 3.0, 6.2.5.1), sized with decoding off; 0 size
 * for an I/O BAR, a missing one, or the upper half of a 64-bit one. */
static u64 bar_info(const struct pci_dev *pci, u32 n, u64 *size)
{
	u32 reg = PCI_BAR0 + 4 * n, lo = pci_read32(pci, reg);
	bool bar64 = (lo & BAR_TYPE_MASK) == BAR_TYPE_64;

	*size = 0;
	if ((lo & BAR_IO) || (bar64 && n + 1 >= PCI_BARS))
		return 0;
	u32 hi = bar64 ? pci_read32(pci, reg + 4) : 0;
	u32 cmd = pci_read32(pci, PCI_COMMAND) & 0xffffu;

	pci_write32(pci, PCI_COMMAND, cmd & ~PCI_COMMAND_MEMORY);
	pci_write32(pci, reg, 0xffffffffu);
	if (bar64)
		pci_write32(pci, reg + 4, 0xffffffffu);
	u64 mask = pci_read32(pci, reg) & BAR_ADDR_MASK;

	mask |= bar64 ? (u64)pci_read32(pci, reg + 4) << 32 : 0xffffffff00000000ull;
	pci_write32(pci, reg, lo);
	if (bar64)
		pci_write32(pci, reg + 4, hi);
	pci_write32(pci, PCI_COMMAND, cmd);
	*size = mask ? ~mask + 1 : 0;
	return ((u64)hi << 32 | lo) & BAR_ADDR_MASK;
}

/*
 * Find the first virtio capability of each type (4.1.4: the driver uses the first it
 * can) and map its block. Each must lie inside its memory BAR. Returns false if the
 * common, notify, ISR or device block is missing or bad (the device block shorter than
 * device_len, what the driver reads in it).
 */
static bool find_layout(const struct pci_dev *pci, bool (*map)(u64, u64), u32 device_len,
			struct layout *l)
{
	u64 bar_base[PCI_BARS] = {0}, bar_size[PCI_BARS] = {0};
	bool mapped[PCI_BARS] = {false};

	*l = (struct layout){0};
	if (!(cfg32(pci, PCI_COMMAND) & PCI_STATUS_CAP_LIST))
		return false;
	u32 at = cfg8(pci, PCI_CAP_PTR) & ~3u;

	for (int n = 0; at && n < PCI_CAP_MAX; n++) {
		if (at < CAP_FIRST || at > CAP_LAST - VCAP_LEN_MIN + 4)
			return false; /* a pointer outside the capability area */
		u32 id = cfg8(pci, at), next = cfg8(pci, at + 1) & ~3u;
		u32 type = cfg8(pci, at + VCAP_TYPE), bar = cfg8(pci, at + VCAP_BAR);

		if (id == PCI_CAP_VENDOR && cfg8(pci, at + 2) >= VCAP_LEN_MIN &&
		    type >= CFG_COMMON && type <= CFG_DEVICE && l->r[type].base == 0 &&
		    bar < PCI_BARS) {
			u32 off = cfg32(pci, at + VCAP_OFFSET), len = cfg32(pci, at + VCAP_LENGTH);

			if (type == CFG_NOTIFY) {
				if (cfg8(pci, at + 2) < VCAP_NOTIFY_LEN)
					return false;
				l->notify_mult = cfg32(pci, at + VCAP_NOTIFY_MULT);
			}
			if (!mapped[bar]) {
				bar_base[bar] = bar_info(pci, bar, &bar_size[bar]);
				if (bar_base[bar] == 0 || bar_size[bar] < PMM_PAGE_SIZE ||
				    bar_size[bar] > BAR_SIZE_MAX ||
				    !map(bar_base[bar], bar_size[bar]))
					return false;
				mapped[bar] = true;
			}
			if (len == 0 || (u64)off + len > bar_size[bar])
				return false; /* the block reaches outside its BAR */
			l->r[type] = (struct region){(uptr)(bar_base[bar] + off), len};
		}
		at = next;
	}
	return l->r[CFG_COMMON].length >= COMMON_LEN && l->r[CFG_NOTIFY].length >= 2 &&
	       l->r[CFG_ISR].length >= 1 && l->r[CFG_DEVICE].length >= device_len;
}

static void write64(uptr addr, u64 v)
{
	/* 64-bit fields may be written as two 32-bit halves, low first (4.1.3.1) */
	mmio_write32(addr, (u32)v);
	mmio_write32(addr + 4, (u32)(v >> 32));
}

static void set_status(uptr common, u8 bits)
{
	mmio_write8(common + COMMON_STATUS, mmio_read8(common + COMMON_STATUS) | bits);
}

/* The 64-bit capacity, read again until the configuration generation is the same
 * before and after (2.5.1, 4.1.4.3); 0 if it never holds still. */
static u64 read_capacity(uptr common, uptr device)
{
	for (int tries = 0; tries < CONFIG_READ_TRIES; tries++) {
		u8 gen = mmio_read8(common + COMMON_GENERATION);
		u64 v = mmio_read32(device + BLK_CFG_CAPACITY);

		v |= (u64)mmio_read32(device + BLK_CFG_CAPACITY + 4) << 32;
		if (gen == mmio_read8(common + COMMON_GENERATION))
			return v;
	}
	return 0;
}

static int fail(uptr common, const char **why, const char *reason)
{
	set_status(common, VIRTIO_STATUS_FAILED);
	*why = reason;
	return -1;
}

/*
 * Initialisation (3.1.1) up to FEATURES_OK: the layout found (device block at least
 * device_len bytes), memory decoding and bus mastering on with INTx off (the PC polls),
 * the device reset, VERSION_1 required and the features in want accepted if offered
 * (*accept). Returns false with a reason in *why.
 */
static bool begin(const struct pci_dev *pci, bool (*map)(u64, u64), u32 device_len, u64 want,
		  struct layout *l, u64 *accept, const char **why)
{
	*why = "not a modern virtio device";
	if (!find_layout(pci, map, device_len, l))
		return false;
	u32 cmd = pci_read32(pci, PCI_COMMAND) & 0xffffu;

	pci_write32(pci, PCI_COMMAND,
		    cmd | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER | PCI_COMMAND_INTX_DISABLE);
	uptr common = l->r[CFG_COMMON].base;

	/* Reset and wait for it, acknowledge, driver. */
	*why = "device did not reset";
	mmio_write8(common + COMMON_STATUS, 0);
	u32 polls = 0;

	while (mmio_read8(common + COMMON_STATUS) != 0 && ++polls < RESET_POLLS)
		;
	if (polls == RESET_POLLS)
		return false;
	set_status(common, VIRTIO_STATUS_ACKNOWLEDGE);
	set_status(common, VIRTIO_STATUS_DRIVER);

	/* Features (6): VERSION_1 required. */
	mmio_write32(common + COMMON_DFSELECT, 1);
	u64 offered = (u64)mmio_read32(common + COMMON_DF) << 32;

	mmio_write32(common + COMMON_DFSELECT, 0);
	offered |= mmio_read32(common + COMMON_DF);
	if (!(offered & (1ull << VIRTIO_F_VERSION_1))) {
		fail(common, why, "no VERSION_1 feature");
		return false;
	}
	*accept = offered & (1ull << VIRTIO_F_VERSION_1 | want);

	mmio_write32(common + COMMON_GFSELECT, 0);
	mmio_write32(common + COMMON_GF, (u32)*accept);
	mmio_write32(common + COMMON_GFSELECT, 1);
	mmio_write32(common + COMMON_GF, (u32)(*accept >> 32));
	set_status(common, VIRTIO_STATUS_FEATURES_OK);
	if (!(mmio_read8(common + COMMON_STATUS) & VIRTIO_STATUS_FEATURES_OK)) {
		fail(common, why, "features refused");
		return false;
	}
	return true;
}

/*
 * Set up queue index (4.1.5.1.3) with VIRTQ_SIZE entries in page (zeroed and filled by
 * the caller); its notify address, checked to lie inside the notify block, goes to
 * *notify. Returns false with a reason in *why (the device marked FAILED).
 */
static bool setup_queue(const struct layout *l, u16 index, uptr page, uptr *notify,
			const char **why)
{
	uptr common = l->r[CFG_COMMON].base;

	mmio_write16(common + COMMON_Q_SELECT, index);
	u16 max = mmio_read16(common + COMMON_Q_SIZE);
	u64 notify_at = (u64)mmio_read16(common + COMMON_Q_NOTIFY_OFF) * l->notify_mult;

	if (max < VIRTQ_SIZE || mmio_read16(common + COMMON_Q_ENABLE) != 0) {
		fail(common, why, "queue unusable");
		return false;
	}
	if (notify_at + 2 > l->r[CFG_NOTIFY].length) {
		fail(common, why, "notify address outside its block");
		return false;
	}
	mmio_write16(common + COMMON_Q_SIZE, VIRTQ_SIZE);
	write64(common + COMMON_Q_DESC, page + QUEUE_OFF_DESC);
	write64(common + COMMON_Q_DRIVER, page + QUEUE_OFF_AVAIL);
	write64(common + COMMON_Q_DEVICE, page + QUEUE_OFF_USED);
	mmio_barrier();
	mmio_write16(common + COMMON_Q_ENABLE, 1);
	*notify = l->r[CFG_NOTIFY].base + (uptr)notify_at;
	return true;
}

int virtio_pci_blk_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size),
			 struct virtio_blk *blk, const char **why)
{
	struct layout l;
	u64 accept;

	*blk = (struct virtio_blk){0};
	*why = "not a virtio block device";
	if (!virtio_pci_is_blk(pci) ||
	    !begin(pci, map, BLK_CFG_LEN, 1ull << VIRTIO_BLK_F_RO, &l, &accept, why))
		return -1;
	uptr common = l.r[CFG_COMMON].base;

	blk->queue = pmm_alloc_page();
	if (!blk->queue)
		return fail(common, why, "out of memory");
	for (usize i = 0; i < PMM_PAGE_SIZE; i++)
		((volatile u8 *)blk->queue)[i] = 0;
	if (!setup_queue(&l, VIRTQ_BLK_REQUESTQ, blk->queue, &blk->notify, why)) {
		pmm_free_page(blk->queue);
		blk->queue = 0;
		return -1;
	}
	blk->base = common;
	blk->pci = true;
	blk->isr = l.r[CFG_ISR].base;
	blk->sectors = read_capacity(common, l.r[CFG_DEVICE].base);
	blk->read_only = (accept & (1ull << VIRTIO_BLK_F_RO)) != 0;
	set_status(common, VIRTIO_STATUS_DRIVER_OK);
	return 0;
}

int virtio_pci_input_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size),
			   struct virtio_input *in, const char **why)
{
	struct layout l;
	u64 accept;

	*in = (struct virtio_input){0};
	*why = "not a virtio input device";
	if (!virtio_pci_is_input(pci) || !begin(pci, map, INPUT_CFG_LEN, 0, &l, &accept, why))
		return -1;
	uptr common = l.r[CFG_COMMON].base;

	/* The configuration may be read only after FEATURES_OK (3.1.1, step 7). */
	if (!virtio_input_identify(l.r[CFG_DEVICE].base, in)) {
		mmio_write8(common + COMMON_STATUS, 0); /* not a keyboard: reset, left alone */
		*why = "not a keyboard";
		return -1;
	}
	if (!virtio_input_fill_queue(in))
		return fail(common, why, "out of memory");
	if (!setup_queue(&l, VIRTIO_INPUT_EVENTQ, in->queue, &in->notify, why)) {
		pmm_free_page(in->queue);
		in->queue = 0;
		return -1;
	}
	in->base = common;
	in->pci = true;
	set_status(common, VIRTIO_STATUS_DRIVER_OK);
	virtio_input_start(in);
	return 0;
}

/* Reset the device and wait until it has (4.1.4.3.2: status reads 0 once done). */
static bool reset(uptr common)
{
	u32 polls = 0;

	mmio_write8(common + COMMON_STATUS, 0);
	while (mmio_read8(common + COMMON_STATUS) != 0 && ++polls < RESET_POLLS)
		;
	return polls < RESET_POLLS;
}

int virtio_pci_rng_read(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), u8 *out,
			u32 len, const char **why)
{
	struct layout l;
	u64 accept;
	uptr notify;

	*why = "not a virtio entropy device";
	if (!virtio_pci_is_rng(pci) || len == 0 || len > VIRTIO_RNG_MAX ||
	    !begin(pci, map, 0, 0, &l, &accept, why))
		return -1;
	uptr common = l.r[CFG_COMMON].base;
	uptr page = pmm_alloc_page();

	if (!page)
		return fail(common, why, "out of memory");
	for (usize i = 0; i < PMM_PAGE_SIZE; i++)
		((volatile u8 *)page)[i] = 0;
	if (!setup_queue(&l, VIRTQ_RNG_REQUESTQ, page, &notify, why)) {
		pmm_free_page(page);
		return -1;
	}
	set_status(common, VIRTIO_STATUS_DRIVER_OK);

	volatile struct virtq_desc *desc = (void *)(page + QUEUE_OFF_DESC);
	volatile struct virtq_avail *avail = (void *)(page + QUEUE_OFF_AVAIL);
	volatile struct virtq_used *used = (void *)(page + QUEUE_OFF_USED);
	volatile u8 *buf = (volatile u8 *)(page + QUEUE_OFF_FREE);

	/* One buffer the device fills (5.4.6), announced as in virtio_blk_rw. */
	desc[0].addr = (u64)(page + QUEUE_OFF_FREE);
	desc[0].len = len;
	desc[0].flags = VIRTQ_DESC_F_WRITE;
	desc[0].next = 0;
	avail->ring[0] = 0;
	mmio_order();
	avail->idx = 1;
	mmio_barrier();
	mmio_write16(notify, VIRTQ_RNG_REQUESTQ);

	u32 polls = 0;

	while (used->idx == 0 && ++polls < RNG_POLL_LIMIT)
		;
	/* Read the length and the data only after seeing the used index move. */
	mmio_order();
	int got = -1;

	*why = "no answer from the device";
	if (used->idx != 0) {
		u32 n = used->ring[0].len;

		*why = "a bad length from the device";
		if (used->ring[0].id == 0 && n > 0 && n <= len) {
			for (u32 i = 0; i < n; i++)
				out[i] = buf[i];
			got = (int)n;
		}
	}
	(void)mmio_read8(l.r[CFG_ISR].base); /* clear what it raised (4.1.4.5) */
	/* Only a device that has reset no longer owns the page; otherwise keep it out of
	 * use for good. */
	if (!reset(common)) {
		*why = "device did not reset";
		return -1;
	}
	for (usize i = 0; i < PMM_PAGE_SIZE; i++)
		((volatile u8 *)page)[i] = 0;
	pmm_free_page(page);
	return got;
}

static uptr zeroed_page(void)
{
	uptr page = pmm_alloc_page();

	for (usize i = 0; page && i < PMM_PAGE_SIZE; i++)
		((volatile u8 *)page)[i] = 0;
	return page;
}

/* Hand receive buffer id back to the device (2.7.13). */
static void rx_give(struct virtio_console *con, u16 id)
{
	volatile struct virtq_avail *avail = (void *)(con->rx + QUEUE_OFF_AVAIL);

	avail->ring[con->rx_avail % VIRTQ_SIZE] = id;
	mmio_order();
	avail->idx = ++con->rx_avail;
	mmio_barrier();
}

int virtio_pci_console_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size),
			     struct virtio_console *con, const char **why)
{
	struct layout l;
	u64 accept;

	*con = (struct virtio_console){0};
	*why = "not a virtio console";
	if (!virtio_pci_is_console(pci) || !begin(pci, map, 0, 0, &l, &accept, why))
		return -1;
	uptr common = l.r[CFG_COMMON].base;

	con->rx = zeroed_page();
	con->tx = zeroed_page();
	if (!con->rx || !con->tx)
		goto out_of_memory;

	/* Every receive buffer is the device's to write (5.3.6.1: never device-readable). */
	volatile struct virtq_desc *desc = (void *)(con->rx + QUEUE_OFF_DESC);

	for (u16 i = 0; i < VIRTQ_SIZE; i++) {
		desc[i].addr = (u64)(con->rx + QUEUE_OFF_FREE + i * CON_RX_BUF);
		desc[i].len = CON_RX_BUF;
		desc[i].flags = VIRTQ_DESC_F_WRITE;
		desc[i].next = 0;
	}
	if (!setup_queue(&l, VIRTQ_CON_RECEIVEQ, con->rx, &con->rx_notify, why) ||
	    !setup_queue(&l, VIRTQ_CON_TRANSMITQ, con->tx, &con->tx_notify, why)) {
		/* FAILED was set, but the device may still own the queues: reset it first. */
		if (reset(common)) {
			pmm_free_page(con->rx);
			pmm_free_page(con->tx);
		}
		*con = (struct virtio_console){0};
		return -1;
	}
	set_status(common, VIRTIO_STATUS_DRIVER_OK);
	for (u16 i = 0; i < VIRTQ_SIZE; i++)
		rx_give(con, i);
	mmio_write16(con->rx_notify, VIRTQ_CON_RECEIVEQ);
	con->ready = true;
	return 0;

out_of_memory:
	if (con->rx)
		pmm_free_page(con->rx);
	if (con->tx)
		pmm_free_page(con->tx);
	*con = (struct virtio_console){0};
	return fail(common, why, "out of memory");
}

void virtio_console_flush(struct virtio_console *con)
{
	if (!con->ready || con->busy || con->tx_len == 0)
		return;
	con->busy = true;

	volatile struct virtq_desc *desc = (void *)(con->tx + QUEUE_OFF_DESC);
	volatile struct virtq_avail *avail = (void *)(con->tx + QUEUE_OFF_AVAIL);
	volatile struct virtq_used *used = (void *)(con->tx + QUEUE_OFF_USED);

	/* One device-readable buffer (5.3.6.1), sent and waited for before the next. */
	desc[0].addr = (u64)(con->tx + QUEUE_OFF_FREE);
	desc[0].len = con->tx_len;
	desc[0].flags = 0;
	desc[0].next = 0;
	avail->ring[con->tx_avail % VIRTQ_SIZE] = 0;
	mmio_order();
	avail->idx = ++con->tx_avail;
	mmio_barrier();
	mmio_write16(con->tx_notify, VIRTQ_CON_TRANSMITQ);

	u32 polls = 0;

	while (used->idx != con->tx_avail && ++polls < CON_POLL_LIMIT)
		;
	/* A device that stopped answering is not written to again: it may still own the
	 * buffer, and every later line would wait the whole time limit. */
	if (polls == CON_POLL_LIMIT)
		con->ready = false;
	con->tx_len = 0;
	con->busy = false;
}

void virtio_console_putc(struct virtio_console *con, char c)
{
	if (!con->ready || con->busy)
		return;
	((volatile char *)(con->tx + QUEUE_OFF_FREE))[con->tx_len++] = c;
	if (c == '\n' || con->tx_len == VIRTIO_CONSOLE_TX_MAX)
		virtio_console_flush(con);
}

int virtio_console_getc(struct virtio_console *con)
{
	virtio_console_flush(con);
	if (!con->ready || con->busy)
		return -1;

	volatile struct virtq_used *used = (void *)(con->rx + QUEUE_OFF_USED);

	while (used->idx != con->rx_used) {
		/* Read the element only after seeing the used index move. */
		mmio_order();
		u32 id = used->ring[con->rx_used % VIRTQ_SIZE].id;
		u32 len = used->ring[con->rx_used % VIRTQ_SIZE].len;

		if (id >= VIRTQ_SIZE) {
			con->ready = false; /* the device broke the ring's rules */
			return -1;
		}
		if (len > CON_RX_BUF)
			len = CON_RX_BUF;
		int c = -1;

		if (con->rx_pos < len)
			c = ((volatile u8 *)(con->rx + QUEUE_OFF_FREE +
					     id * CON_RX_BUF))[con->rx_pos++];
		if (con->rx_pos >= len) {
			/* Buffer used up: back to the device. */
			con->rx_pos = 0;
			con->rx_used++;
			rx_give(con, (u16)id);
			mmio_write16(con->rx_notify, VIRTQ_CON_RECEIVEQ);
		}
		if (c >= 0)
			return c;
	}
	return -1;
}
