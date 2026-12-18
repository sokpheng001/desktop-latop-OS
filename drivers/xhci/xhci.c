/*
 * Project: Wyrm OS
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
 * USB 2.0 9.4.3). A boot keyboard or mouse (USB HID 1.11, 4.2) gets its interrupt IN endpoint
 * configured (4.3.5, 4.6.6) and is set to the boot protocol; its reports then arrive on
 * that endpoint's transfer ring (4.11.4.1). Polled: the interrupter stays off, and the
 * event ring is read from the timer tick once the devices are set up.
 *
 * As with the disk drivers there is no IOMMU yet, so the controller only gets the pages
 * it needs: the context table (with the event ring table), the command ring, the event
 * ring, the scratchpad pages it asks for, one data page, and for each device its input
 * and device contexts and one transfer ring (a keyboard or mouse: one more ring and a report
 * page). Descriptors and reports are untrusted input and are checked before use. Its answers are
 * checked, every wait has a time limit, and a controller that fails is not used again.
 */

#include "arch.h"
#include "drivers/usb.h"
#include "drivers/usb_hid.h"
#include "drivers/usb_msc.h"
#include "drivers/usb_report.h"
#include "drivers/xhci.h"
#include "hal.h"
#include "keyboard.h"
#include "lib/string.h"
#include "mmio.h"
#include "pmm.h"
#include "pointer.h"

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
#define TRB_CONFIGURE_EP     12u
#define TRB_NORMAL	     1u
#define TRB_ISP		     (1u << 2) /* an event if the transfer comes up short */
#define TRB_SETUP	     2u
#define TRB_DATA	     3u
#define TRB_STATUS	     4u
#define TRB_IOC		     (1u << 5)	/* interrupt (event) on completion */
#define TRB_IDT		     (1u << 6)	/* immediate data: the setup packet is in the TRB */
#define TRB_DIR_IN	     (1u << 16) /* data stage direction */
#define TRB_TRT_IN	     (3u << 16) /* setup stage: an IN data stage follows */
#define TRB_SLOT(s)	     ((u32)(s) << 24)
#define CODE_SHORT_PACKET    13u
#define EVENT_EP(c)	     (((c) >> 16) & 0x1fu) /* endpoint ID (DCI) */
#define EVENT_RESIDUAL(s)    ((s) & 0xffffffu)	   /* bytes not transferred */
#define EP0_DCI		     1u /* device context index of the default control endpoint */

/* Contexts (6.2): input control, slot and endpoint contexts of 32 or 64 bytes. */
#define CTX_SLOT_SPEED(s)     ((u32)(s) << 20)
#define CTX_SLOT_ENTRIES(n)   ((u32)(n) << 27)
#define CTX_SLOT_PORT(p)      ((u32)(p) << 16)
#define CTX_EP_CERR3	      (3u << 1)
#define CTX_EP_TYPE_CONTROL   (4u << 3)
#define CTX_EP_TYPE_INTR_IN   (7u << 3)
#define CTX_EP_TYPE_BULK_IN   (6u << 3)
#define CTX_EP_TYPE_BULK_OUT  (2u << 3)
#define CTX_EP_INTERVAL(i)    ((u32)(i) << 16)
#define CTX_EP_ESIT(m)	      ((u32)(m) << 16) /* max payload per service interval */
#define CTX_SLOT_ENTRIES_MASK (0x1fu << 27)
#define CTX_EP_MPS(m)	      ((u32)(m) << 16)
#define CTX_EP_DCS	      (1u << 0)
#define CTX_EP_AVG_TRB_8      8u
#define ADD_SLOT	      (1u << 0)
#define ADD_EP0		      (1u << 1)

/* USB requests (USB 2.0, 9.3, 9.4.3, 9.6.1). */
#define USB_DIR_IN_STANDARD_DEVICE  0x80u
#define USB_GET_DESCRIPTOR	    6u
#define USB_DESC_DEVICE		    1u
#define USB_DEVICE_DESC_LEN	    18u
#define USB_DEVICE_DESC_FIRST	    8u /* enough for bMaxPacketSize0 */
#define USB_DIR_OUT_STANDARD_DEVICE 0x00u
#define USB_DIR_OUT_CLASS_IFACE	    0x21u
#define USB_SET_CONFIGURATION	    9u
#define USB_DESC_CONFIG		    2u
#define USB_CONFIG_DESC_LEN	    9u
#define USB_CONFIG_MAX		    1024u /* most of a configuration read */
#define HID_SET_IDLE		    0x0au /* HID 1.11, 7.2.4 */
#define USB_DIR_IN_STANDARD_IFACE   0x81u
#define HID_DESC_REPORT		    0x22u /* HID 1.11, 7.1.1: the report descriptor */
#define HID_SET_PROTOCOL	    0x0bu /* HID 1.11, 7.2.6 */
#define HID_PROTOCOL_BOOT	    0u
#define MSC_CSW_AT		    64u	 /* in x->data: the CBW at 0, then the CSW */
#define MSC_DATA_AT		    512u /* and command data */
#define MSC_READY_TRIES		    5u
#define MSC_READY_WAIT_MS	    100u
#define HID_REPORT_MAX		    64u /* largest report buffer asked for */
#define PORT_RESET_MS		    500u
#define TRB_CODE(status)	    ((status) >> 24)
#define CODE_SUCCESS		    1u
#define RING_TRBS		    (PMM_PAGE_SIZE / TRB_SIZE) /* 256 per page */
#define ERST_OFFSET		    2048u /* event ring table, after 256 context pointers */
#define SCRATCH_MAX		    (PMM_PAGE_SIZE / 8)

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

/* Take the next event the controller posted into ev, if there is one, and give its place
 * back to the controller (4.9.4). */
static bool next_event(struct xhci *x, u32 ev[4])
{
	const u32 *e = (const u32 *)(x->event_ring + x->event_index * TRB_SIZE);
	u32 control = mmio_read32((uptr)&e[3]);

	if ((control & TRB_CYCLE) != (x->event_cycle ? TRB_CYCLE : 0))
		return false;
	mmio_barrier();
	ev[0] = e[0];
	ev[1] = e[1];
	ev[2] = e[2];
	ev[3] = control;
	if (++x->event_index == RING_TRBS) {
		x->event_index = 0;
		x->event_cycle = !x->event_cycle;
	}
	wr64(x->rt, RT_IR0 + IR_ERDP,
	     (u64)(uptr)(x->event_ring + x->event_index * TRB_SIZE) | ERDP_EHB);
	return true;
}

/*
 * Wait for an event of the given type about the TRB at address at (6.4.2), skipping other
 * events (port changes). Returns its completion code (0 if none came in time) and its
 * control dword (slot and endpoint) in *control_out.
 */
static u32 wait_event(struct xhci *x, u32 type, u64 at, u32 *control_out, u32 *status_out)
{
	u64 start = hal_counter();
	u64 limit = hal_counter_freq() / 1000 * COMMAND_MS;

	u32 ev[4];

	while (hal_counter() - start <= limit) {
		if (!next_event(x, ev))
			continue; /* nothing new */
		u64 pointer = (u64)ev[0] | (u64)ev[1] << 32;

		if (TRB_TYPE_OF(ev[3]) == type && pointer == at) {
			*control_out = ev[3];
			if (status_out)
				*status_out = ev[2];
			return TRB_CODE(ev[2]) ? TRB_CODE(ev[2]) : 0xffu;
		}
	}
	return 0;
}

/* Run a command and wait for its Command Completion Event (4.6.1): its completion code,
 * and the slot it names in *slot. */
static u32 run_command(struct xhci *x, u32 p0, u32 p1, u32 control, u32 *slot)
{
	u32 c = 0,
	    code = wait_event(x, TRB_CMD_COMPLETION, push_command(x, p0, p1, 0, control), &c, NULL);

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

	if (base == 0 || size < PMM_PAGE_SIZE || size > BAR_SIZE_MAX)
		return -1;

	/* Memory decoding and bus mastering for this device only; its INTx line off. The
	 * registers are checked and mapped by xhci_probe_mmio. */
	u32 cmd = pci_read32(pci, PCI_COMMAND) & 0xffffu;

	pci_write32(pci, PCI_COMMAND,
		    cmd | PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER | PCI_COMMAND_INTX_DISABLE);
	return xhci_probe_mmio(base, size, map, x, why);
}

int xhci_probe_mmio(u64 base, u64 size, bool (*map)(u64 addr, u64 size), struct xhci *x,
		    const char **why)
{
	*x = (struct xhci){0};
	*why = "registers cannot be mapped";
	if (base == 0 || (base & (PMM_PAGE_SIZE - 1)) || size < PMM_PAGE_SIZE ||
	    size > BAR_SIZE_MAX || !map(base, size))
		return -1;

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
 * A control transfer on the default endpoint (4.11.2.2; USB 2.0, 9.3): the setup packet
 * (bmRequestType, bRequest, wValue, wIndex, wLength = len), an IN data stage into x->data
 * if len is not 0, and the status stage in the other direction.
 */
static bool control(struct xhci *x, struct xhci_device *d, u32 type, u32 request, u32 value,
		    u32 index, u32 len)
{
	u32 setup0 = type | request << 8 | value << 16;
	u32 setup1 = index | len << 16;
	u64 data = (u64)(uptr)x->data;
	u32 c = 0;

	memset(x->data, 0, PMM_PAGE_SIZE);
	push_trb(d->ep0_ring, &d->ep0_index, &d->ep0_cycle, setup0, setup1, 8,
		 TRB_TYPE(TRB_SETUP) | TRB_IDT | (len ? TRB_TRT_IN : 0));
	if (len)
		push_trb(d->ep0_ring, &d->ep0_index, &d->ep0_cycle, (u32)data, (u32)(data >> 32),
			 len, TRB_TYPE(TRB_DATA) | TRB_DIR_IN);
	u64 status = push_trb(d->ep0_ring, &d->ep0_index, &d->ep0_cycle, 0, 0, 0,
			      TRB_TYPE(TRB_STATUS) | TRB_IOC | (len ? 0 : TRB_DIR_IN));

	mmio_barrier();
	mmio_write32(x->db + 4 * d->slot, EP0_DCI); /* the device's doorbell: endpoint 0 */
	u32 code = wait_event(x, TRB_TRANSFER_EVENT, status, &c, NULL);

	mmio_barrier();
	return (code == CODE_SUCCESS || code == CODE_SHORT_PACKET) && (c >> 24) == d->slot;
}

/*
 * GET_DESCRIPTOR(DEVICE) for len bytes (USB 2.0, 9.4.3). The descriptor lands in x->data;
 * returns how many bytes of it can be used, or -1.
 */
static int get_device_descriptor(struct xhci *x, struct xhci_device *d, u32 len)
{
	if (!control(x, d, USB_DIR_IN_STANDARD_DEVICE, USB_GET_DESCRIPTOR, USB_DESC_DEVICE << 8, 0,
		     len))
		return -1;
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
	free_page(d->hid_ring);
	free_page(d->hid_buf);
	free_page(d->msc_in_ring);
	free_page(d->msc_out_ring);
	free_page(d->msc_buf);
	*d = (struct xhci_device){0};
}

/* The endpoint context's Interval (6.2.3.6): periods of 2^n * 125 us. Full and low
 * speed give bInterval in 1 ms frames (rounded down to a power of two, 8 ms to 128 ms
 * here), high and super speed give 2^(bInterval - 1) microframes. */
static u32 interval_of(enum xhci_speed s, u8 b)
{
	if (s == XHCI_SPEED_HIGH || s == XHCI_SPEED_SUPER)
		return b == 0 ? 0 : b > 16 ? 15 : b - 1u;
	u32 microframes = (b ? b : 1u) * 8u, n = 3;

	while (n < 10 && (2u << n) <= microframes)
		n++;
	return n;
}

/*
 * Read the device's first configuration descriptor into x->data: its first 9 bytes give
 * its whole length (USB 2.0, 9.6.3), of which at most USB_CONFIG_MAX bytes are read.
 * Returns how many bytes to search, or 0.
 */
static u32 read_config(struct xhci *x, struct xhci_device *d)
{
	if (!control(x, d, USB_DIR_IN_STANDARD_DEVICE, USB_GET_DESCRIPTOR, USB_DESC_CONFIG << 8, 0,
		     USB_CONFIG_DESC_LEN))
		return 0;
	u32 total = le16(x->data + 2);

	if (total < USB_CONFIG_DESC_LEN)
		return 0;
	if (total > USB_CONFIG_MAX)
		total = USB_CONFIG_MAX;
	if (!control(x, d, USB_DIR_IN_STANDARD_DEVICE, USB_GET_DESCRIPTOR, USB_DESC_CONFIG << 8, 0,
		     total))
		return 0;
	return total;
}

/* Start an input context for Configure Endpoint (4.6.6): the slot context as the
 * controller has it, with entries up to last_dci, and the input control context adding
 * the slot. Endpoints are added with ep_context. */
static void add_contexts(struct xhci *x, struct xhci_device *d, u32 last_dci)
{
	u32 *icc = ctx_at(x, d->in_ctx, 0), *sc = ctx_at(x, d->in_ctx, 1);
	const u32 *out_slot = ctx_at(x, d->out_ctx, 0);

	memset(d->in_ctx, 0, PMM_PAGE_SIZE);
	mmio_barrier();
	icc[1] = ADD_SLOT;
	sc[0] = (out_slot[0] & ~CTX_SLOT_ENTRIES_MASK) | CTX_SLOT_ENTRIES(last_dci);
	sc[1] = out_slot[1];
	sc[2] = out_slot[2];
}

/* Add endpoint dci to the input context (6.2.3): its type, packet size, interval and
 * transfer ring; interrupt endpoints carry their payload per interval. */
static void ep_context(struct xhci *x, struct xhci_device *d, u32 dci, u32 type, u32 mps,
		       u32 interval, u8 *ring_page)
{
	u32 *ep = ctx_at(x, d->in_ctx, dci + 1);
	u64 ring = (u64)(uptr)ring_page;

	ctx_at(x, d->in_ctx, 0)[1] |= 1u << dci;
	ep[0] = CTX_EP_INTERVAL(interval);
	ep[1] = CTX_EP_CERR3 | type | CTX_EP_MPS(mps);
	ep[2] = (u32)ring | CTX_EP_DCS;
	ep[3] = (u32)(ring >> 32);
	ep[4] = mps | (type == CTX_EP_TYPE_INTR_IN ? CTX_EP_ESIT(mps) : 0);
}

/*
 * A HID interface without a boot protocol whose report descriptor (GET_DESCRIPTOR of
 * type Report on the interface, HID 1.11, 7.1.1) describes a tablet: its layout goes to
 * d->tablet_layout. Reading the report descriptor overwrites the configuration in
 * x->data; if the device is no tablet it is read again, for the checks that follow.
 */
static bool tablet_find(struct xhci *x, struct xhci_device *d, u32 total, struct usb_hid_iface *f)
{
	if (usb_hid_find_report(x->data, total, f) != 0 || f->report_len > USB_REPORT_DESC_MAX)
		return false;
	if (control(x, d, USB_DIR_IN_STANDARD_IFACE, USB_GET_DESCRIPTOR, HID_DESC_REPORT << 8,
		    f->number, f->report_len) &&
	    usb_tablet_parse(x->data, f->report_len, &d->tablet_layout) == 0 &&
	    d->tablet_layout.report_bits + (d->tablet_layout.report_id ? 8u : 0u) <=
		(f->max_packet < HID_REPORT_MAX ? f->max_packet : HID_REPORT_MAX) * 8u)
		return true;
	(void)read_config(x, d);
	return false;
}

/*
 * If the device has a boot keyboard interface, or else a boot mouse interface, or else a
 * tablet: configure its interrupt IN endpoint (Configure Endpoint, 4.6.6), select the
 * configuration and (keyboard and mouse) the boot protocol; a tablet stays in the report
 * protocol, its default (HID 1.11, 7.2.6). Returns 1 for a keyboard, mouse or tablet, 0
 * if it is none of them, -1 if setting it up failed half way.
 */
static int hid_init(struct xhci *x, struct xhci_device *d, u32 total)
{
	bool mouse = false, tablet = false;
	struct usb_hid_iface f;

	if (usb_hid_find_boot(x->data, total, USB_HID_PROTOCOL_KEYBOARD, &f) != 0) {
		if (usb_hid_find_boot(x->data, total, USB_HID_PROTOCOL_MOUSE, &f) == 0)
			mouse = true;
		else if (tablet_find(x, d, total, &f))
			tablet = true;
		else
			return 0;
	}

	u32 dci = (f.endpoint & 0x0fu) * 2 + 1; /* an IN endpoint's context index (4.5.1) */
	u32 mps = f.max_packet;

	d->hid_len = mps < HID_REPORT_MAX ? mps : HID_REPORT_MAX;
	d->hid_ring = zeroed_page();
	d->hid_buf = zeroed_page();
	if (!d->hid_ring || !d->hid_buf)
		return -1;
	d->hid_cycle = true;

	add_contexts(x, d, dci);
	ep_context(x, d, dci, CTX_EP_TYPE_INTR_IN, mps, interval_of(d->speed, f.interval),
		   d->hid_ring);
	if (!context_command(x, d, TRB_CONFIGURE_EP))
		return -1;

	/* then the device: its configuration, boot reports, and reports only on changes */
	if (!control(x, d, USB_DIR_OUT_STANDARD_DEVICE, USB_SET_CONFIGURATION, f.config_value, 0,
		     0) ||
	    (!tablet && !control(x, d, USB_DIR_OUT_CLASS_IFACE, HID_SET_PROTOCOL, HID_PROTOCOL_BOOT,
				 f.number, 0)))
		return -1;
	/* optional for the device (HID 1.11, 7.2.4): a refusal is not an error, and it is
	 * the last request on this endpoint */
	(void)control(x, d, USB_DIR_OUT_CLASS_IFACE, HID_SET_IDLE, 0, f.number, 0);
	d->hid_dci = dci;
	d->keyboard = !mouse && !tablet;
	d->mouse = mouse;
	d->tablet = tablet;
	return 1;
}

/*
 * A bulk transfer of len bytes between data (in a page the device may use) and the
 * device's bulk IN or OUT endpoint (4.11.2.1): one Normal TRB and the doorbell, then its
 * event, taken from the event ring here. After enumeration the timer tick reads the
 * event ring too, so callers then hold interrupts off (xhci_msc_read). *done: bytes moved.
 */
static void handle_event(struct xhci *x, const u32 ev[4]);

static bool bulk(struct xhci *x, struct xhci_device *d, bool in, u8 *data, u32 len, u32 *done)
{
	u64 buf = (u64)(uptr)data;
	u32 ev[4];
	u64 start = hal_counter(), limit = hal_counter_freq() / 1000 * COMMAND_MS;

	d->msc_wait_dci = in ? d->msc_in_dci : d->msc_out_dci;
	d->msc_wait_trb =
	    in ? push_trb(d->msc_in_ring, &d->msc_in_index, &d->msc_in_cycle, (u32)buf,
			  (u32)(buf >> 32), len, TRB_TYPE(TRB_NORMAL) | TRB_IOC | TRB_ISP)
	       : push_trb(d->msc_out_ring, &d->msc_out_index, &d->msc_out_cycle, (u32)buf,
			  (u32)(buf >> 32), len, TRB_TYPE(TRB_NORMAL) | TRB_IOC);
	d->msc_waiting = true;
	mmio_barrier();
	mmio_write32(x->db + 4 * d->slot, d->msc_wait_dci);
	/* every event goes through handle_event, so keyboards keep working meanwhile */
	while (d->msc_waiting && hal_counter() - start <= limit)
		if (next_event(x, ev))
			handle_event(x, ev);
	mmio_barrier();
	u32 code = TRB_CODE(d->msc_event), residual = EVENT_RESIDUAL(d->msc_event);

	if (d->msc_waiting || (code != CODE_SUCCESS && code != CODE_SHORT_PACKET) ||
	    residual > len) {
		d->msc_waiting = false;
		return false;
	}
	*done = len - residual;
	return true;
}

/*
 * One SCSI command over Bulk-Only Transport (BOT 1.0, 5): the CBW out, data_len bytes in
 * (into data, a page the device may write; *got: how many came), the CSW in. Returns the CSW status
 * (USB_MSC_PASSED, ...), or -1 if the transport failed or the CSW is not valid.
 */
static int scsi(struct xhci *x, struct xhci_device *d, const u8 *cdb, u32 cdb_len, u8 *data,
		u32 data_len, u32 *got)
{
	u32 tag = ++d->msc_tag, done = 0;

	*got = 0;
	memset(x->data, 0, MSC_DATA_AT);
	if (data_len)
		memset(data, 0, data_len);
	if (!usb_msc_cbw(x->data, tag, data_len, true, cdb, cdb_len) ||
	    !bulk(x, d, false, x->data, USB_MSC_CBW_LEN, &done) || done != USB_MSC_CBW_LEN)
		return -1;
	if (data_len && !bulk(x, d, true, data, data_len, got))
		return -1;
	if (!bulk(x, d, true, x->data + MSC_CSW_AT, USB_MSC_CSW_LEN, &done))
		return -1;
	return usb_msc_csw(x->data + MSC_CSW_AT, done, tag, data_len);
}

/* Wait ms milliseconds. */
static void delay_ms(u32 ms)
{
	u64 start = hal_counter(), limit = hal_counter_freq() / 1000 * ms;

	while (hal_counter() - start < limit)
		;
}

/*
 * If the device has a mass storage interface (SCSI over Bulk-Only Transport): configure
 * its bulk endpoints, select the configuration, and ask what it is (INQUIRY: a disk),
 * whether it is ready (TEST UNIT READY, with REQUEST SENSE to clear a pending condition
 * such as "medium changed") and how large it is (READ CAPACITY). Returns 1 for a stick,
 * 0 if it is not one, -1 if setting it up failed half way.
 */
static int msc_init(struct xhci *x, struct xhci_device *d, u32 total)
{
	struct usb_iface f;
	u32 got;

	if (usb_find_interface(x->data, total, USB_CLASS_MSC, USB_MSC_SUBCLASS_SCSI,
			       USB_MSC_PROTOCOL_BOT, USB_NEED_BULK_IN | USB_NEED_BULK_OUT, &f) != 0)
		return 0;
	d->msc_in_dci = (f.bulk_in.address & 0x0fu) * 2 + 1;
	d->msc_out_dci = (f.bulk_out.address & 0x0fu) * 2;
	d->msc_in_ring = zeroed_page();
	d->msc_out_ring = zeroed_page();
	d->msc_buf = zeroed_page();
	if (!d->msc_in_ring || !d->msc_out_ring || !d->msc_buf)
		return -1;
	d->msc_in_cycle = d->msc_out_cycle = true;
	add_contexts(x, d, d->msc_in_dci > d->msc_out_dci ? d->msc_in_dci : d->msc_out_dci);
	ep_context(x, d, d->msc_in_dci, CTX_EP_TYPE_BULK_IN, f.bulk_in.max_packet, 0,
		   d->msc_in_ring);
	ep_context(x, d, d->msc_out_dci, CTX_EP_TYPE_BULK_OUT, f.bulk_out.max_packet, 0,
		   d->msc_out_ring);
	if (!context_command(x, d, TRB_CONFIGURE_EP) ||
	    !control(x, d, USB_DIR_OUT_STANDARD_DEVICE, USB_SET_CONFIGURATION, f.config_value, 0,
		     0))
		return -1;

	const u8 inquiry[6] = {SCSI_INQUIRY, 0, 0, 0, SCSI_INQUIRY_LEN, 0};
	const u8 ready[6] = {SCSI_TEST_UNIT_READY};
	const u8 sense[6] = {SCSI_REQUEST_SENSE, 0, 0, 0, SCSI_SENSE_LEN, 0};
	const u8 capacity[10] = {SCSI_READ_CAPACITY_10};

	if (scsi(x, d, inquiry, sizeof(inquiry), x->data + MSC_DATA_AT, SCSI_INQUIRY_LEN, &got) !=
		USB_MSC_PASSED ||
	    !usb_msc_inquiry(x->data + MSC_DATA_AT, got, &d->msc_id))
		return -1;
	for (u32 tries = 0;; tries++) {
		int st = scsi(x, d, ready, sizeof(ready), NULL, 0, &got);

		if (st == USB_MSC_PASSED)
			break;
		if (st != USB_MSC_FAILED || tries + 1 == MSC_READY_TRIES ||
		    scsi(x, d, sense, sizeof(sense), x->data + MSC_DATA_AT, SCSI_SENSE_LEN, &got) !=
			USB_MSC_PASSED)
			return -1;
		delay_ms(MSC_READY_WAIT_MS);
	}
	if (scsi(x, d, capacity, sizeof(capacity), x->data + MSC_DATA_AT, SCSI_CAPACITY_LEN,
		 &got) != USB_MSC_PASSED ||
	    !usb_msc_capacity(x->data + MSC_DATA_AT, got, &d->msc_blocks, &d->msc_block_size))
		return -1;
	d->storage = true;
	return 1;
}

/* Ask a keyboard or mouse for its next report: one Normal TRB on its ring, and its
 * doorbell. */
static void hid_queue(struct xhci *x, struct xhci_device *d)
{
	u64 buf = (u64)(uptr)d->hid_buf;

	d->hid_trb = push_trb(d->hid_ring, &d->hid_index, &d->hid_cycle, (u32)buf, (u32)(buf >> 32),
			      d->hid_len, TRB_TYPE(TRB_NORMAL) | TRB_IOC | TRB_ISP);
	mmio_barrier();
	mmio_write32(x->db + 4 * d->slot, d->hid_dci);
}

/*
 * One event while the devices are in use (4.11.4.1): a report from a keyboard or mouse
 * (handled, and the next one asked for), or the end of a stick's bulk transfer (noted for
 * bulk(), which waits for it). Anything else is dropped.
 */
static void handle_event(struct xhci *x, const u32 ev[4])
{
	if (TRB_TYPE_OF(ev[3]) != TRB_TRANSFER_EVENT)
		return; /* port changes: not handled yet */
	u64 pointer = (u64)ev[0] | (u64)ev[1] << 32;
	u32 slot = ev[3] >> 24, ep = EVENT_EP(ev[3]);
	struct xhci_device *d = NULL;

	/* every entry: the device being set up is not counted yet; empty entries have slot 0,
	 * which no event names */
	for (u32 k = 0; k < XHCI_MAX_DEVICES && !d; k++) {
		struct xhci_device *c = &x->devices[k];

		if (c->slot != slot)
			continue;
		if (c->msc_waiting && c->msc_wait_trb == pointer && ep == c->msc_wait_dci) {
			c->msc_waiting = false;
			c->msc_event = ev[2];
			return;
		}
		if ((c->keyboard || c->mouse || c->tablet) && !c->hid_failed && c->hid_dci == ep &&
		    c->hid_trb == pointer)
			d = c;
	}
	if (!d)
		return; /* not about a transfer we asked for */
	u32 code = TRB_CODE(ev[2]), residual = EVENT_RESIDUAL(ev[2]);

	if ((code != CODE_SUCCESS && code != CODE_SHORT_PACKET) || residual > d->hid_len) {
		d->hid_failed = true; /* the endpoint halted: this device stops */
		return;
	}
	mmio_barrier();
	struct usb_mouse_move m;
	struct usb_tablet_pos p;

	if (d->keyboard)
		usb_kbd_report(d->hid_state, d->hid_buf, d->hid_len - residual, keyboard_event);
	else if (d->mouse && usb_mouse_report(d->hid_buf, d->hid_len - residual, &m))
		pointer_event(m.dx, m.dy, m.buttons);
	else if (d->tablet &&
		 usb_tablet_report(&d->tablet_layout, d->hid_buf, d->hid_len - residual, &p))
		pointer_absolute(p.x, p.x_range, p.y, p.y_range, p.buttons);
	hid_queue(x, d);
}

void xhci_poll(struct xhci *x)
{
	u32 ev[4];

	if (x->failed || !x->polling)
		return;
	/* at most one ring's worth per call, so a flood cannot hold the tick */
	for (u32 n = 0; n < RING_TRBS && next_event(x, ev); n++)
		handle_event(x, ev);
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
		int kind = -1;

		if (device_init(x, d, port)) {
			u32 total = read_config(x, d);

			kind = total ? hid_init(x, d, total) : 0;
			if (kind == 0 && total)
				kind = msc_init(x, d, total);
		}
		if (kind >= 0)
			x->device_count++;
		else
			device_release(x, d);
	}
	/* From here the event ring belongs to xhci_poll. */
	x->polling = true;
	for (u32 k = 0; k < x->device_count; k++)
		if (x->devices[k].keyboard || x->devices[k].mouse || x->devices[k].tablet)
			hid_queue(x, &x->devices[k]);
	return x->device_count;
}

int xhci_msc_read(struct xhci *x, struct xhci_device *d, u64 lba, void *buf, u32 count)
{
	u32 bs = d->msc_block_size, per = bs ? PMM_PAGE_SIZE / bs : 0;
	u8 *out = buf;

	if (x->failed || !d->storage || d->msc_failed || per == 0 || lba > d->msc_blocks ||
	    count > d->msc_blocks - lba)
		return -1;
	/* READ (10) (SBC-3, 5.11) a page at a time into the stick's own page, then copied out:
	 * the caller's buffer is never handed to the device. */
	while (count) {
		u32 n = count < per ? count : per, got = 0;
		u8 cdb[10] = {SCSI_READ_10, 0, (u8)(lba >> 24), (u8)(lba >> 16), (u8)(lba >> 8),
			      (u8)lba,	    0, (u8)(n >> 8),	(u8)n,		 0};
		unsigned long flags = arch_irq_save(); /* the event ring is ours meanwhile */
		int st = scsi(x, d, cdb, sizeof(cdb), d->msc_buf, n * bs, &got);

		if (st == USB_MSC_FAILED) {
			/* clear the device's error condition, then report it */
			u32 ignored;
			const u8 sense[6] = {SCSI_REQUEST_SENSE, 0, 0, 0, SCSI_SENSE_LEN, 0};

			if (scsi(x, d, sense, sizeof(sense), x->data + MSC_DATA_AT, SCSI_SENSE_LEN,
				 &ignored) != USB_MSC_PASSED)
				d->msc_failed = true;
		} else if (st != USB_MSC_PASSED) {
			d->msc_failed = true; /* transport broken: would need a reset (BOT 5.3.4) */
		}
		arch_irq_restore(flags);
		if (st != USB_MSC_PASSED || got != n * bs)
			return -1;
		memcpy(out, d->msc_buf, n * bs);
		out += n * bs;
		lba += n;
		count -= n;
	}
	return 0;
}
