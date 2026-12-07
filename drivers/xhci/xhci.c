/*
 * Project: OS-001
 * Date: 2026-12-07
 * Authors: kwan, oda, sokpheng001
 *
 * xHCI USB host controller driver, written from the eXtensible Host Controller Interface
 * for Universal Serial Bus specification, revision 1.2 (section numbers below). This step
 * takes the controller from the firmware (the USB legacy support capability, 7.1), resets
 * it, sets up the device context table, the command ring and one event ring (4.2), starts
 * it and checks that it completes a No Op command. Then each port with a device is reset
 * if it needs it (4.3.1), a device slot enabled, the device addressed (4.3.2 to 4.3.4)
 * and its device descriptor read with a control transfer on its default endpoint (4.11.2.2,
 * USB 2.0 9.4.3). Polled: the interrupter stays off.
 *
 * As with the disk drivers there is no IOMMU yet, so the controller only gets the pages
 * it needs: the context table (with the event ring table), the command ring, the event
 * ring, the scratchpad pages it asks for, one data page, and for each device its input
 * and device contexts and one transfer ring. Device descriptors are untrusted input and
 * are checked before use. Its answers are checked, every wait has a
 * time limit, and a controller that fails is not used again.
 */

#include "drivers/xhci.h"
#include "hal.h"
#include "lib/string.h"
#include "mmio.h"
#include "pmm.h"

/* PCI configuration registers (PCI Local Bus Specification 3.0, 6.2). */
#define PCI_COMMAND		 0x04
#define PCI_COMMAND_MEMORY	 (1u << 1)
#define PCI_COMMAND_BUS_MASTER	 (1u << 2)
#define PCI_COMMAND_INTX_DISABLE (1u << 10)
#define PCI_BAR0		 0x10
#define BAR_MEM_TYPE_MASK	 0x6u
#define BAR_MEM_TYPE_64		 0x4u
#define BAR_ADDR_MASK		 (~(u64)0xf)
#define BAR_SIZE_MAX		 (1u << 20) /* sanity limit for the register block */

/* Capability registers (5.3). */
/* CAPLENGTH (bits 7:0) and HCIVERSION (bits 31:16), read as one dword: some controllers
 * answer only dword reads there. */
#define CAP_LENGTH_VERSION 0x00
#define CAP_HCSPARAMS1	   0x04
#define CAP_HCSPARAMS2	   0x08
#define CAP_HCCPARAMS1	   0x10
#define CAP_DBOFF	   0x14
#define CAP_RTSOFF	   0x18
#define HCS1_SLOTS(v)	   ((v) & 0xffu)
#define HCS1_PORTS(v)	   ((v) >> 24)
#define HCS2_SCRATCH(v)	   ((((v) >> 21) & 0x1fu) << 5 | ((v) >> 27)) /* Hi << 5 | Lo */
#define HCC1_CSZ	   (1u << 2)
#define HCC1_XECP(v)	   ((v) >> 16) /* first extended capability, in dwords */

/* Operational registers (5.4). */
#define OP_USBCMD	0x00
#define OP_USBSTS	0x04
#define OP_PAGESIZE	0x08
#define OP_DNCTRL	0x14
#define OP_CRCR		0x18 /* 64 bits */
#define OP_DCBAAP	0x30 /* 64 bits */
#define OP_CONFIG	0x38
#define OP_PORTSC(n)	(0x400u + 0x10u * ((n) - 1))
#define CMD_RUN		(1u << 0)
#define CMD_HCRST	(1u << 1)
#define STS_HCH		(1u << 0)  /* halted */
#define STS_HSE		(1u << 2)  /* host system error */
#define STS_CNR		(1u << 11) /* controller not ready */
#define STS_HCE		(1u << 12) /* host controller error */
#define PAGESIZE_4K	(1u << 0)
#define CRCR_RCS	(1u << 0) /* ring cycle state */
#define PORTSC_CCS	(1u << 0) /* a device is connected */
#define PORTSC_SPEED(v) (((v) >> 10) & 0xfu)
#define PORTSC_PED	(1u << 1)  /* enabled; writing 1 disables it */
#define PORTSC_PR	(1u << 4)  /* reset */
#define PORTSC_PRC	(1u << 21) /* reset change, cleared by writing 1 */
/* Bits kept when writing PORTSC (5.4.8): power, indicator, wake enables; the change
 * bits and PED are cleared by writing 1, so they are written as 0 unless meant. */
#define PORTSC_KEEP	((1u << 9) | (3u << 14) | (7u << 25))

/* Runtime registers: interrupter 0 (5.5.2). */
#define RT_IR0	  0x20
#define IR_IMAN	  0x00
#define IR_ERSTSZ 0x08
#define IR_ERSTBA 0x10	    /* 64 bits */
#define IR_ERDP	  0x18	    /* 64 bits */
#define ERDP_EHB  (1u << 3) /* event handler busy, cleared by writing 1 */

/* Extended capabilities (7): USB legacy support (7.1). */
#define XCAP_ID(v)	   ((v) & 0xffu)
#define XCAP_NEXT(v)	   (((v) >> 8) & 0xffu)
#define XCAP_LEGACY	   1u
#define LEGSUP_BIOS_OWNED  (1u << 16)
#define LEGSUP_OS_OWNED	   (1u << 24)
#define LEGCTL_SMI_ENABLES 0x0000e011u /* bits 0, 4, 13, 14, 15 */
#define XCAP_MAX	   64	       /* most capabilities followed */

/* Transfer request blocks (4.11, 6.4): 16 bytes; type in control bits 15:10. */
#define TRB_SIZE	     16u
#define TRB_CYCLE	     (1u << 0)
#define TRB_TOGGLE	     (1u << 1) /* link TRB: toggle the cycle state */
#define TRB_TYPE(t)	     ((u32)(t) << 10)
#define TRB_TYPE_OF(c)	     (((c) >> 10) & 0x3fu)
#define TRB_LINK	     6u
#define TRB_NOOP_CMD	     23u
#define TRB_CMD_COMPLETION   33u
#define TRB_TRANSFER_EVENT   32u
#define TRB_ENABLE_SLOT	     9u
#define TRB_DISABLE_SLOT     10u
#define TRB_ADDRESS_DEVICE   11u
#define TRB_EVALUATE_CONTEXT 13u
#define TRB_SETUP	     2u
#define TRB_DATA	     3u
#define TRB_STATUS	     4u
#define TRB_IOC		     (1u << 5)	/* interrupt (event) on completion */
#define TRB_IDT		     (1u << 6)	/* immediate data: the setup packet is in the TRB */
#define TRB_DIR_IN	     (1u << 16) /* data stage direction */
#define TRB_TRT_IN	     (3u << 16) /* setup stage: an IN data stage follows */
#define TRB_SLOT(s)	     ((u32)(s) << 24)
#define CODE_SHORT_PACKET    13u
#define EP0_DCI		     1u /* device context index of the default control endpoint */

/* Contexts (6.2): input control, slot and endpoint contexts of 32 or 64 bytes. */
#define CTX_SLOT_SPEED(s)   ((u32)(s) << 20)
#define CTX_SLOT_ENTRIES(n) ((u32)(n) << 27)
#define CTX_SLOT_PORT(p)    ((u32)(p) << 16)
#define CTX_EP_CERR3	    (3u << 1)
#define CTX_EP_TYPE_CONTROL (4u << 3)
#define CTX_EP_MPS(m)	    ((u32)(m) << 16)
#define CTX_EP_DCS	    (1u << 0)
#define CTX_EP_AVG_TRB_8    8u
#define ADD_SLOT	    (1u << 0)
#define ADD_EP0		    (1u << 1)

/* USB requests (USB 2.0, 9.3, 9.4.3, 9.6.1). */
#define USB_DIR_IN_STANDARD_DEVICE 0x80u
#define USB_GET_DESCRIPTOR	   6u
#define USB_DESC_DEVICE		   1u
#define USB_DEVICE_DESC_LEN	   18u
#define USB_DEVICE_DESC_FIRST	   8u /* enough for bMaxPacketSize0 */
#define PORT_RESET_MS		   500u
#define TRB_CODE(status)	   ((status) >> 24)
#define CODE_SUCCESS		   1u
#define RING_TRBS		   (PMM_PAGE_SIZE / TRB_SIZE) /* 256 per page */
#define ERST_OFFSET		   2048u /* event ring table, after 256 context pointers */
#define SCRATCH_MAX		   (PMM_PAGE_SIZE / 8)

/* Time limits: reset and halting (5.4.1: 16 ms for halting; resets are given longer), one
 * command, the firmware's handover. */
#define RESET_MS   1000u
#define COMMAND_MS 1000u
#define HANDOFF_MS 2000u

static u32 rd(uptr base, u32 reg)
{
	return mmio_read32(base + reg);
}

static void wr(uptr base, u32 reg, u32 v)
{
	mmio_write32(base + reg, v);
}

/* 64-bit registers as two 32-bit accesses, low half first (5.1). */
static void wr64(uptr base, u32 reg, u64 v)
{
	wr(base, reg, (u32)v);
	wr(base, reg + 4, (u32)(v >> 32));
}

/* Wait until (reg & mask) == want, at most ms milliseconds. */
static bool wait_reg(uptr base, u32 reg, u32 mask, u32 want, u32 ms)
{
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * ms;

	while ((rd(base, reg) & mask) != want)
		if (hal_counter() - start > limit)
			return false;
	return true;
}

/* The size of the memory BAR at offset bar (PCI 3.0, 6.2.5.1): write all ones with
 * decoding off and read back which address bits the device implements. */
static u64 bar_size(const struct pci_dev *pci, bool bar64)
{
	u32 cmd = pci_read32(pci, PCI_COMMAND) & 0xffffu;
	u32 lo = pci_read32(pci, PCI_BAR0), hi = bar64 ? pci_read32(pci, PCI_BAR0 + 4) : 0;

	pci_write32(pci, PCI_COMMAND, cmd & ~PCI_COMMAND_MEMORY);
	pci_write32(pci, PCI_BAR0, 0xffffffffu);
	if (bar64)
		pci_write32(pci, PCI_BAR0 + 4, 0xffffffffu);
	u64 mask = pci_read32(pci, PCI_BAR0) & BAR_ADDR_MASK;

	mask |= bar64 ? (u64)pci_read32(pci, PCI_BAR0 + 4) << 32 : 0xffffffff00000000ull;
	pci_write32(pci, PCI_BAR0, lo);
	if (bar64)
		pci_write32(pci, PCI_BAR0 + 4, hi);
	pci_write32(pci, PCI_COMMAND, cmd);
	return mask ? ~mask + 1 : 0;
}

/* Take the controller from the firmware (7.1.1) and turn off its SMIs (7.1.2). */
static bool take_from_firmware(struct xhci *x, u64 size)
{
	u32 off = HCC1_XECP(rd(x->cap, CAP_HCCPARAMS1)) * 4;

	for (int n = 0; off != 0 && n < XCAP_MAX; n++) {
		if (off + 8 > size)
			return false; /* a pointer out of the register block */
		u32 v = rd(x->cap, off);

		if (XCAP_ID(v) == XCAP_LEGACY) {
			wr(x->cap, off, v | LEGSUP_OS_OWNED);
			if (!wait_reg(x->cap, off, LEGSUP_BIOS_OWNED, 0, HANDOFF_MS))
				return false;
			wr(x->cap, off + 4, rd(x->cap, off + 4) & ~LEGCTL_SMI_ENABLES);
			return true;
		}
		u32 next = XCAP_NEXT(v) * 4;

		if (next == 0)
			break;
		off += next;
	}
	return true; /* no legacy support capability: the firmware never had it */
}

/* Put a TRB on a ring (4.9.2); the last TRB of the ring's page links back to its start
 * and toggles the cycle state. Returns the TRB's address. */
static u64 push_trb(u8 *ring, u32 *index, bool *cycle, u32 p0, u32 p1, u32 status, u32 control)
{
	u32 *trb = (u32 *)(ring + *index * TRB_SIZE);
	u64 at = (u64)(uptr)trb;

	trb[0] = p0;
	trb[1] = p1;
	trb[2] = status;
	mmio_barrier();
	trb[3] = control | (*cycle ? TRB_CYCLE : 0); /* last: hands the TRB over */
	if (++*index == RING_TRBS - 1) {
		u32 *link = (u32 *)(ring + *index * TRB_SIZE);
		u64 first = (u64)(uptr)ring;

		link[0] = (u32)first;
		link[1] = (u32)(first >> 32);
		link[2] = 0;
		mmio_barrier();
		link[3] = TRB_TYPE(TRB_LINK) | TRB_TOGGLE | (*cycle ? TRB_CYCLE : 0);
		*index = 0;
		*cycle = !*cycle;
	}
	return at;
}

/* Put a command TRB on the command ring and ring the controller's doorbell (4.6.1). */
static u64 push_command(struct xhci *x, u32 p0, u32 p1, u32 status, u32 control)
{
	u64 at = push_trb(x->cmd_ring, &x->cmd_index, &x->cmd_cycle, p0, p1, status, control);

	mmio_barrier();
	mmio_write32(x->db, 0); /* doorbell 0: the command ring */
	return at;
}

/*
 * Wait for an event of the given type about the TRB at address at (6.4.2), skipping other
 * events (port changes). Returns its completion code (0 if none came in time) and its
 * control dword (slot and endpoint) in *control_out.
 */
static u32 wait_event(struct xhci *x, u32 type, u64 at, u32 *control_out)
{
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * COMMAND_MS;

	while (hal_counter() - start <= limit) {
		const u32 *ev = (const u32 *)(x->event_ring + x->event_index * TRB_SIZE);
		u32 control = mmio_read32((uptr)&ev[3]);

		if ((control & TRB_CYCLE) != (x->event_cycle ? TRB_CYCLE : 0))
			continue; /* nothing new */
		mmio_barrier();
		u64 pointer = (u64)ev[0] | (u64)ev[1] << 32;
		u32 status = ev[2];

		/* consume it: advance the dequeue pointer and tell the controller (4.9.4) */
		if (++x->event_index == RING_TRBS) {
			x->event_index = 0;
			x->event_cycle = !x->event_cycle;
		}
		wr64(x->rt, RT_IR0 + IR_ERDP,
		     (u64)(uptr)(x->event_ring + x->event_index * TRB_SIZE) | ERDP_EHB);
		if (TRB_TYPE_OF(control) == type && pointer == at) {
			*control_out = control;
			return TRB_CODE(status) ? TRB_CODE(status) : 0xffu;
		}
	}
	return 0;
}

/* Run a command and wait for its Command Completion Event (4.6.1): its completion code,
 * and the slot it names in *slot. */
static u32 run_command(struct xhci *x, u32 p0, u32 p1, u32 control, u32 *slot)
{
	u32 c = 0,
	    code = wait_event(x, TRB_CMD_COMPLETION, push_command(x, p0, p1, 0, control), &c);

	if (slot)
		*slot = c >> 24;
	return code;
}

static void free_page(void *p)
{
	if (p)
		pmm_free_page((uptr)p);
}

/* Give back the pages of a controller that cannot be used, once it is stopped. */
static int release(struct xhci *x, bool started)
{
	if (started) {
		wr(x->op, OP_USBCMD, 0);
		if (!wait_reg(x->op, OP_USBSTS, STS_HCH, STS_HCH, RESET_MS))
			return -1; /* still running: its pages are never handed out again */
	}
	if (x->scratch) {
		for (u32 i = 0; i < x->scratch_count; i++)
			free_page((void *)(uptr)x->scratch[i]);
		free_page(x->scratch);
	}
	free_page(x->dcbaa);
	free_page(x->cmd_ring);
	free_page(x->event_ring);
	x->scratch = NULL;
	x->dcbaa = x->cmd_ring = x->event_ring = NULL;
	x->failed = true;
	return -1;
}

static u8 *zeroed_page(void)
{
	u8 *p = (u8 *)pmm_alloc_page();

	if (p)
		memset(p, 0, PMM_PAGE_SIZE);
	return p;
}

int xhci_probe(const struct pci_dev *pci, bool (*map)(u64 addr, u64 size), struct xhci *x,
	       const char **why)
{
	u32 bar = pci_read32(pci, PCI_BAR0);
	bool bar64 = (bar & BAR_MEM_TYPE_MASK) == BAR_MEM_TYPE_64;
	u64 base = bar & BAR_ADDR_MASK;

	*x = (struct xhci){0};
	*why = "registers cannot be mapped";
	if (bar & 1u)
		return -1; /* an I/O BAR, not memory */
	if (bar64)
		base |= (u64)pci_read32(pci, PCI_BAR0 + 4) << 32;
	u64 size = bar_size(pci, bar64);

	if (base == 0 || size < PMM_PAGE_SIZE || size > BAR_SIZE_MAX || !map(base, size))
		return -1;

	/* Memory decoding and bus mastering for this device only; its INTx line off. */
	u32 cmd = pci_read32(pci, PCI_COMMAND) & 0xffffu;

	pci_write32(pci, PCI_COMMAND,
		    cmd | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER | PCI_COMMAND_INTX_DISABLE);

	x->cap = (uptr)base;
	u32 length_version = rd(x->cap, CAP_LENGTH_VERSION);
	u32 caplength = length_version & 0xffu;
	u32 hcs1 = rd(x->cap, CAP_HCSPARAMS1), hcs2 = rd(x->cap, CAP_HCSPARAMS2);
	u32 dboff = rd(x->cap, CAP_DBOFF) & ~3u, rtsoff = rd(x->cap, CAP_RTSOFF) & ~0x1fu;

	x->version = length_version >> 16;
	x->max_slots = HCS1_SLOTS(hcs1);
	x->max_ports = HCS1_PORTS(hcs1);
	x->ctx64 = rd(x->cap, CAP_HCCPARAMS1) & HCC1_CSZ;
	x->scratch_count = HCS2_SCRATCH(hcs2);
	x->op = x->cap + caplength;
	x->rt = x->cap + rtsoff;
	x->db = x->cap + dboff;

	/* Every register used must lie inside the register block. */
	*why = "registers out of range";
	if (caplength < 0x20 || x->max_slots == 0 || x->max_ports == 0 ||
	    (u64)caplength + OP_PORTSC(x->max_ports) + 0x10 > size ||
	    (u64)rtsoff + RT_IR0 + 0x20 > size || (u64)dboff + 4 * (x->max_slots + 1) > size)
		return -1;
	*why = "controller not supported";
	if (!(rd(x->op, OP_PAGESIZE) & PAGESIZE_4K) || x->scratch_count > SCRATCH_MAX)
		return -1;
	*why = "the firmware did not hand it over";
	if (!take_from_firmware(x, size))
		return -1;

	/* Reset (4.2): wait until ready, stop it, reset, wait until ready again. */
	*why = "controller did not reset";
	if (!wait_reg(x->op, OP_USBSTS, STS_CNR, 0, RESET_MS))
		return -1;
	wr(x->op, OP_USBCMD, rd(x->op, OP_USBCMD) & ~CMD_RUN);
	if (!wait_reg(x->op, OP_USBSTS, STS_HCH, STS_HCH, RESET_MS))
		return -1;
	wr(x->op, OP_USBCMD, CMD_HCRST);
	if (!wait_reg(x->op, OP_USBCMD, CMD_HCRST, 0, RESET_MS) ||
	    !wait_reg(x->op, OP_USBSTS, STS_CNR, 0, RESET_MS))
		return -1;

	*why = "out of memory";
	x->dcbaa = zeroed_page();
	x->cmd_ring = zeroed_page();
	x->event_ring = zeroed_page();
	if (!x->dcbaa || !x->cmd_ring || !x->event_ring)
		return release(x, false);
	/* Scratchpad buffers the controller asked for (4.20): their pointers in a page,
	 * found through entry 0 of the context table. */
	if (x->scratch_count) {
		x->scratch = (u64 *)zeroed_page();
		if (!x->scratch)
			return release(x, false);
		for (u32 i = 0; i < x->scratch_count; i++) {
			u8 *p = zeroed_page();

			if (!p) {
				x->scratch_count = i;
				return release(x, false);
			}
			x->scratch[i] = (u64)(uptr)p;
		}
		((u64 *)x->dcbaa)[0] = (u64)(uptr)x->scratch;
	}

	/* Rings (4.2): device slots enabled, context table, command ring with cycle 1,
	 * one event ring segment for interrupter 0 (its interrupts stay off). */
	u32 *erst = (u32 *)(x->dcbaa + ERST_OFFSET);
	u64 ring = (u64)(uptr)x->event_ring;

	x->cmd_cycle = x->event_cycle = true;
	erst[0] = (u32)ring;
	erst[1] = (u32)(ring >> 32);
	erst[2] = RING_TRBS;
	wr(x->op, OP_CONFIG, x->max_slots);
	wr(x->op, OP_DNCTRL, 0);
	wr64(x->op, OP_DCBAAP, (u64)(uptr)x->dcbaa);
	wr64(x->op, OP_CRCR, (u64)(uptr)x->cmd_ring | CRCR_RCS);
	wr(x->rt, RT_IR0 + IR_IMAN, 0);
	wr(x->rt, RT_IR0 + IR_ERSTSZ, 1);
	wr64(x->rt, RT_IR0 + IR_ERDP, ring);
	wr64(x->rt, RT_IR0 + IR_ERSTBA, (u64)(uptr)erst);
	mmio_barrier();

	*why = "controller did not start";
	wr(x->op, OP_USBCMD, CMD_RUN);
	if (!wait_reg(x->op, OP_USBSTS, STS_HCH, 0, RESET_MS) ||
	    (rd(x->op, OP_USBSTS) & (STS_HSE | STS_HCE)))
		return release(x, true);

	/* It must complete a No Op command (4.6.2). */
	*why = "controller did not answer a command";
	if (run_command(x, 0, 0, TRB_TYPE(TRB_NOOP_CMD), NULL) != CODE_SUCCESS)
		return release(x, true);
	return 0;
}

enum xhci_speed xhci_port_speed(const struct xhci *x, u32 port)
{
	if (x->failed || port == 0 || port > x->max_ports)
		return XHCI_SPEED_NONE;

	u32 sc = rd(x->op, OP_PORTSC(port));

	if (sc == 0xffffffffu || !(sc & PORTSC_CCS))
		return XHCI_SPEED_NONE;
	u32 speed = PORTSC_SPEED(sc);

	return speed >= XHCI_SPEED_FULL && speed <= XHCI_SPEED_SUPER ? (enum xhci_speed)speed
								     : XHCI_SPEED_SUPER;
}

/* The context at index i (0: input control or slot, ...) of a context page. */
static u32 *ctx_at(const struct xhci *x, u8 *page, u32 i)
{
	return (u32 *)(page + i * (x->ctx64 ? 64u : 32u));
}

/* Reset a USB 2 port that is not enabled yet (4.3.1; USB 3 ports enable themselves) and
 * check that it is enabled afterwards. */
static bool port_enable(struct xhci *x, u32 port)
{
	u32 sc = rd(x->op, OP_PORTSC(port));

	if (sc & PORTSC_PED)
		return true;
	wr(x->op, OP_PORTSC(port), (sc & PORTSC_KEEP) | PORTSC_PR);
	if (!wait_reg(x->op, OP_PORTSC(port), PORTSC_PRC, PORTSC_PRC, PORT_RESET_MS))
		return false;
	sc = rd(x->op, OP_PORTSC(port));
	wr(x->op, OP_PORTSC(port), (sc & PORTSC_KEEP) | PORTSC_PRC);
	return (sc & (PORTSC_PED | PORTSC_CCS)) == (PORTSC_PED | PORTSC_CCS);
}

/* The default control endpoint's largest packet until the descriptor says (4.3.3). */
static u32 default_max_packet(enum xhci_speed s)
{
	return s == XHCI_SPEED_SUPER ? 512 : s == XHCI_SPEED_HIGH ? 64 : 8;
}

/* The default endpoint's context: control, three retries, its transfer ring. */
static void ep0_context(struct xhci *x, struct xhci_device *d, u32 max_packet)
{
	u32 *ep0 = ctx_at(x, d->in_ctx, 2);
	u64 ring = (u64)(uptr)d->ep0_ring;

	ep0[1] = CTX_EP_CERR3 | CTX_EP_TYPE_CONTROL | CTX_EP_MPS(max_packet);
	ep0[2] = (u32)ring | CTX_EP_DCS;
	ep0[3] = (u32)(ring >> 32);
	ep0[4] = CTX_EP_AVG_TRB_8;
}

/* Run a command that takes the device's input context (Address Device, Evaluate
 * Context). */
static bool context_command(struct xhci *x, struct xhci_device *d, u32 type)
{
	u64 in = (u64)(uptr)d->in_ctx;

	mmio_barrier();
	return run_command(x, (u32)in, (u32)(in >> 32), TRB_TYPE(type) | TRB_SLOT(d->slot), NULL) ==
	       CODE_SUCCESS;
}

/*
 * GET_DESCRIPTOR(DEVICE) for len bytes on the default endpoint (USB 2.0, 9.4.3): setup,
 * IN data and OUT status stages (4.11.2.2). The descriptor lands in x->data; returns how
 * many bytes of it can be used, or -1.
 */
static int get_device_descriptor(struct xhci *x, struct xhci_device *d, u32 len)
{
	/* setup packet: bmRequestType, bRequest, wValue (type << 8 | index), wIndex, wLength */
	u32 setup0 = USB_DIR_IN_STANDARD_DEVICE | USB_GET_DESCRIPTOR << 8 | USB_DESC_DEVICE << 24;
	u32 setup1 = len << 16;
	u64 data = (u64)(uptr)x->data;
	u32 control = 0;

	memset(x->data, 0, PMM_PAGE_SIZE);
	push_trb(d->ep0_ring, &d->ep0_index, &d->ep0_cycle, setup0, setup1, 8,
		 TRB_TYPE(TRB_SETUP) | TRB_IDT | TRB_TRT_IN);
	push_trb(d->ep0_ring, &d->ep0_index, &d->ep0_cycle, (u32)data, (u32)(data >> 32), len,
		 TRB_TYPE(TRB_DATA) | TRB_DIR_IN);
	u64 status = push_trb(d->ep0_ring, &d->ep0_index, &d->ep0_cycle, 0, 0, 0,
			      TRB_TYPE(TRB_STATUS) | TRB_IOC);

	mmio_barrier();
	mmio_write32(x->db + 4 * d->slot, EP0_DCI); /* the device's doorbell: endpoint 0 */
	u32 code = wait_event(x, TRB_TRANSFER_EVENT, status, &control);

	if ((code != CODE_SUCCESS && code != CODE_SHORT_PACKET) || (control >> 24) != d->slot)
		return -1;
	mmio_barrier();
	/* bLength and bDescriptorType: a device descriptor, no longer than the standard's */
	if (x->data[1] != USB_DESC_DEVICE || x->data[0] < USB_DEVICE_DESC_FIRST ||
	    x->data[0] > USB_DEVICE_DESC_LEN)
		return -1;
	return x->data[0] < len ? x->data[0] : (int)len;
}

static u16 le16(const u8 *p)
{
	return (u16)(p[0] | p[1] << 8);
}

/* bMaxPacketSize0 in bytes: 8, 16, 32 or 64; SuperSpeed gives an exponent, 9 (512). */
static u32 max_packet_of(const struct xhci_device *d, u8 value)
{
	if (d->speed == XHCI_SPEED_SUPER)
		return value == 9 ? 512 : 0;
	return value == 8 || value == 16 || value == 32 || value == 64 ? value : 0;
}

/* Set up the device on port: slot, address, device descriptor. */
static bool device_init(struct xhci *x, struct xhci_device *d, u32 port)
{
	u32 slot;

	*d = (struct xhci_device){.port = port, .ep0_cycle = true};
	if (!port_enable(x, port))
		return false;
	d->speed = xhci_port_speed(x, port);
	if (d->speed == XHCI_SPEED_NONE)
		return false;
	if (run_command(x, 0, 0, TRB_TYPE(TRB_ENABLE_SLOT), &slot) != CODE_SUCCESS || slot == 0 ||
	    slot > x->max_slots)
		return false;
	d->slot = slot;

	d->in_ctx = zeroed_page();
	d->out_ctx = zeroed_page();
	d->ep0_ring = zeroed_page();
	if (!d->in_ctx || !d->out_ctx || !d->ep0_ring)
		return false;
	((u64 *)x->dcbaa)[slot] = (u64)(uptr)d->out_ctx;

	/* Address Device (4.3.3): the slot context and the default endpoint */
	u32 mps = default_max_packet(d->speed);
	u32 *icc = ctx_at(x, d->in_ctx, 0), *sc = ctx_at(x, d->in_ctx, 1);

	icc[1] = ADD_SLOT | ADD_EP0;
	sc[0] = CTX_SLOT_SPEED(d->speed) | CTX_SLOT_ENTRIES(1);
	sc[1] = CTX_SLOT_PORT(port);
	ep0_context(x, d, mps);
	if (!context_command(x, d, TRB_ADDRESS_DEVICE))
		return false;

	/* The first 8 bytes give the endpoint's real packet size; if it differs, the
	 * controller is told before the whole descriptor is read (4.3.5, 4.6.7). */
	if (get_device_descriptor(x, d, USB_DEVICE_DESC_FIRST) < (int)USB_DEVICE_DESC_FIRST)
		return false;
	u32 real = max_packet_of(d, x->data[7]);

	if (real == 0)
		return false;
	if (real != mps) {
		memset(d->in_ctx, 0, PMM_PAGE_SIZE);
		icc[1] = ADD_EP0;
		ctx_at(x, d->in_ctx, 2)[1] = CTX_EP_CERR3 | CTX_EP_TYPE_CONTROL | CTX_EP_MPS(real);
		if (!context_command(x, d, TRB_EVALUATE_CONTEXT))
			return false;
	}
	d->max_packet0 = (u8)(real > 255 ? 255 : real);

	if (get_device_descriptor(x, d, USB_DEVICE_DESC_LEN) != (int)USB_DEVICE_DESC_LEN)
		return false;
	const u8 *desc = x->data;

	d->usb_version = le16(desc + 2);
	d->device_class = desc[4];
	d->subclass = desc[5];
	d->protocol = desc[6];
	d->vendor = le16(desc + 8);
	d->product = le16(desc + 10);
	return true;
}

/* Give back what a device that failed was given: its slot, then its pages. */
static void device_release(struct xhci *x, struct xhci_device *d)
{
	if (d->slot) {
		run_command(x, 0, 0, TRB_TYPE(TRB_DISABLE_SLOT) | TRB_SLOT(d->slot), NULL);
		((u64 *)x->dcbaa)[d->slot] = 0;
	}
	free_page(d->in_ctx);
	free_page(d->out_ctx);
	free_page(d->ep0_ring);
	*d = (struct xhci_device){0};
}

u32 xhci_enumerate(struct xhci *x)
{
	if (x->failed)
		return 0;
	if (!x->data)
		x->data = zeroed_page();
	if (!x->data)
		return 0;
	for (u32 port = 1; port <= x->max_ports && x->device_count < XHCI_MAX_DEVICES; port++) {
		struct xhci_device *d = &x->devices[x->device_count];

		if (xhci_port_speed(x, port) == XHCI_SPEED_NONE)
			continue;
		if (device_init(x, d, port))
			x->device_count++;
		else
			device_release(x, d);
	}
	return x->device_count;
}
