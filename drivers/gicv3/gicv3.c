/*
 * Project: Wyrm OS
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * Arm GICv3 driver. Register maps and the start-up sequence from the Arm Generic
 * Interrupt Controller Architecture Specification, GIC architecture version 3 and
 * version 4 (Arm IHI 0069H): chapter 12 (distributor 12.9, redistributor 12.10-12.11,
 * CPU interface system registers 12.2) and 4.1 (affinity routing, which the kernel
 * uses: GICD_CTLR.ARE). The kernel runs in non-secure EL1 and takes group 1 interrupts.
 */

#include "drivers/gicv3.h"
#include "mmio.h"

/* Distributor (12.9). */
#define GICD_CTLR	0x0000
#define GICD_TYPER	0x0004
#define GICD_IGROUPR	0x0080
#define GICD_ISENABLER	0x0100
#define GICD_ICENABLER	0x0180
#define GICD_ISPENDR	0x0200
#define GICD_ICPENDR	0x0280
#define GICD_IPRIORITYR 0x0400
#define GICD_IROUTER	0x6000
#define GICD_PIDR2_V3	0xffe8 /* in the 64 KiB GICv3 frame */
#define GICD_PIDR2_V2	0x0fe8 /* in the 4 KiB GICv2 frame (IHI 0048B, 4.3.38) */

#define GICD_CTLR_ENABLE_G1NS (1u << 1)
#define GICD_CTLR_ARE_NS      (1u << 4)
#define GICD_CTLR_RWP	      (1u << 31)
#define PIDR2_ARCHREV_SHIFT   4
#define PIDR2_ARCHREV_MASK    0xfu

/* Redistributor: RD_base frame (12.10), then the SGI_base frame 64 KiB above it. */
#define GICR_CTLR	     0x0000
#define GICR_TYPER	     0x0008
#define GICR_WAKER	     0x0014
#define GICR_SGI	     0x10000
#define GICR_IGROUPR0	     (GICR_SGI + 0x0080)
#define GICR_ISENABLER0	     (GICR_SGI + 0x0100)
#define GICR_ICENABLER0	     (GICR_SGI + 0x0180)
#define GICR_ISPENDR0	     (GICR_SGI + 0x0200)
#define GICR_ICPENDR0	     (GICR_SGI + 0x0280)
#define GICR_IPRIORITYR	     (GICR_SGI + 0x0400)
#define GICR_FRAMES_V3	     0x20000 /* RD_base and SGI_base */
#define GICR_FRAMES_V4	     0x40000 /* plus VLPI_base and a reserved frame */
#define GICR_TYPER_VLPIS     (1ull << 1)
#define GICR_TYPER_LAST	     (1ull << 4)
#define GICR_TYPER_AFF_SHIFT 32
#define GICR_CTLR_RWP	     (1u << 3)
#define GICR_WAKER_SLEEP     (1u << 1) /* ProcessorSleep */
#define GICR_WAKER_ASLEEP    (1u << 2) /* ChildrenAsleep */
#define GICR_MAX_FRAMES	     512u      /* a walk never goes further */

/* MPIDR_EL1 affinity fields: Aff0-2 in bits 23:0, Aff3 in bits 39:32. */
#define MPIDR_AFF012_MASK 0xffffffull
#define MPIDR_AFF3_SHIFT  32
#define MPIDR_AFF3_MASK	  0xffull

#define ICC_SRE_SRE	   (1u << 0)
#define ICC_SGI1R_AFF1	   16
#define ICC_SGI1R_INTID	   24
#define ICC_SGI1R_AFF2	   32
#define ICC_SGI1R_AFF3	   48
#define ICC_IAR_INTID_MASK 0xffffffu

#define IRQS_PER_WORD	     32u
#define GIC_FIRST_SPI	     32u
#define GIC_MAX_IRQS	     1020u
#define GIC_DEFAULT_PRIORITY 0xa0u
#define GIC_PRIORITY_MASK    0xf0u
#define BYTE_x4(b)	     ((u32)(b) * 0x01010101u)
#define RWP_POLLS	     1000000u

/* The CPU interface system registers (12.2), by their encodings. */
#define ICC_SRE_EL1	"S3_0_C12_C12_5"
#define ICC_PMR_EL1	"S3_0_C4_C6_0"
#define ICC_BPR1_EL1	"S3_0_C12_C12_3"
#define ICC_IGRPEN1_EL1 "S3_0_C12_C12_7"
#define ICC_IAR1_EL1	"S3_0_C12_C12_0"
#define ICC_EOIR1_EL1	"S3_0_C12_C12_1"
#define ICC_SGI1R_EL1	"S3_0_C12_C11_5"

#define read_sysreg(name, v)  __asm__ volatile("mrs %0, " name : "=r"(v))
#define write_sysreg(name, v) __asm__ volatile("msr " name ", %0" : : "r"((u64)(v)) : "memory")

static u64 mpidr(void)
{
	u64 v;

	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(v));
	return v;
}

static void isb(void)
{
	__asm__ volatile("isb" : : : "memory");
}

static void wait_clear(uptr reg, u32 bit)
{
	for (u32 i = 0; i < RWP_POLLS && (mmio_read32(reg) & bit); i++)
		;
}

u32 gic_arch_version(uptr dist_base)
{
	u32 v =
	    (mmio_read32(dist_base + GICD_PIDR2_V2) >> PIDR2_ARCHREV_SHIFT) & PIDR2_ARCHREV_MASK;

	/* A GICv3 distributor reads 0 there (reserved); a GICv2 one has no 0xffe8. */
	if (v == 2 || v == 1)
		return v;
	return (mmio_read32(dist_base + GICD_PIDR2_V3) >> PIDR2_ARCHREV_SHIFT) & PIDR2_ARCHREV_MASK;
}

u32 gicv3_num_irqs(const struct gicv3 *gic)
{
	u32 lines = mmio_read32(gic->dist_base + GICD_TYPER) & 0x1fu; /* ITLinesNumber */
	u32 n = IRQS_PER_WORD * (lines + 1);

	return n > GIC_MAX_IRQS ? GIC_MAX_IRQS : n;
}

/* This core's redistributor: the one whose GICR_TYPER affinity is the core's MPIDR. */
static uptr find_redist(uptr base)
{
	u64 m = mpidr();
	u64 aff = (m & MPIDR_AFF012_MASK) | (((m >> MPIDR_AFF3_SHIFT) & MPIDR_AFF3_MASK) << 24);

	for (u32 i = 0; i < GICR_MAX_FRAMES; i++) {
		u64 typer = mmio_read64(base + GICR_TYPER);

		if ((typer >> GICR_TYPER_AFF_SHIFT) == aff)
			return base;
		if (typer & GICR_TYPER_LAST)
			break;
		base += (typer & GICR_TYPER_VLPIS) ? GICR_FRAMES_V4 : GICR_FRAMES_V3;
	}
	return 0;
}

bool gicv3_init(struct gicv3 *gic)
{
	u32 n = gicv3_num_irqs(gic);
	u64 m = mpidr();

	gic->rd_base = find_redist(gic->redist_base);
	if (!gic->rd_base)
		return false;

	/* Distributor: off, affinity routing on, every SPI disabled, group 1, routed here. */
	mmio_write32(gic->dist_base + GICD_CTLR, 0);
	wait_clear(gic->dist_base + GICD_CTLR, GICD_CTLR_RWP);
	mmio_write32(gic->dist_base + GICD_CTLR, GICD_CTLR_ARE_NS);
	wait_clear(gic->dist_base + GICD_CTLR, GICD_CTLR_RWP);
	for (u32 i = GIC_FIRST_SPI; i < n; i += IRQS_PER_WORD) {
		mmio_write32(gic->dist_base + GICD_ICENABLER + i / 8, 0xffffffffu);
		mmio_write32(gic->dist_base + GICD_ICPENDR + i / 8, 0xffffffffu);
		mmio_write32(gic->dist_base + GICD_IGROUPR + i / 8, 0xffffffffu);
	}
	for (u32 i = GIC_FIRST_SPI; i < n; i += 4)
		mmio_write32(gic->dist_base + GICD_IPRIORITYR + i, BYTE_x4(GIC_DEFAULT_PRIORITY));
	/* GICD_IROUTER<n>: Aff3 in bits 39:32, Aff2-0 in bits 23:0, as MPIDR. */
	for (u32 i = GIC_FIRST_SPI; i < n; i++)
		mmio_write64(gic->dist_base + GICD_IROUTER + 8 * i,
			     m & (MPIDR_AFF012_MASK | (MPIDR_AFF3_MASK << MPIDR_AFF3_SHIFT)));
	wait_clear(gic->dist_base + GICD_CTLR, GICD_CTLR_RWP);
	mmio_write32(gic->dist_base + GICD_CTLR, GICD_CTLR_ARE_NS | GICD_CTLR_ENABLE_G1NS);
	wait_clear(gic->dist_base + GICD_CTLR, GICD_CTLR_RWP);

	/* Redistributor: wake it (12.11.40), then its SGIs and PPIs as the SPIs above. */
	mmio_write32(gic->rd_base + GICR_WAKER,
		     mmio_read32(gic->rd_base + GICR_WAKER) & ~GICR_WAKER_SLEEP);
	wait_clear(gic->rd_base + GICR_WAKER, GICR_WAKER_ASLEEP);
	mmio_write32(gic->rd_base + GICR_ICENABLER0, 0xffffffffu);
	mmio_write32(gic->rd_base + GICR_ICPENDR0, 0xffffffffu);
	mmio_write32(gic->rd_base + GICR_IGROUPR0, 0xffffffffu);
	for (u32 i = 0; i < GIC_FIRST_SPI; i += 4)
		mmio_write32(gic->rd_base + GICR_IPRIORITYR + i, BYTE_x4(GIC_DEFAULT_PRIORITY));
	wait_clear(gic->rd_base + GICR_CTLR, GICR_CTLR_RWP);

	/* CPU interface: system registers on, priority mask, no grouping, group 1 on. */
	u64 sre;

	read_sysreg(ICC_SRE_EL1, sre);
	write_sysreg(ICC_SRE_EL1, sre | ICC_SRE_SRE);
	isb();
	write_sysreg(ICC_PMR_EL1, GIC_PRIORITY_MASK);
	write_sysreg(ICC_BPR1_EL1, 0);
	write_sysreg(ICC_IGRPEN1_EL1, 1);
	isb();
	return true;
}

void gicv3_enable(const struct gicv3 *gic, u32 irq)
{
	u32 bit = 1u << (irq % IRQS_PER_WORD);

	if (irq < GIC_FIRST_SPI)
		mmio_write32(gic->rd_base + GICR_ISENABLER0, bit);
	else
		mmio_write32(gic->dist_base + GICD_ISENABLER + (irq / IRQS_PER_WORD) * 4, bit);
}

void gicv3_disable(const struct gicv3 *gic, u32 irq)
{
	u32 bit = 1u << (irq % IRQS_PER_WORD);

	if (irq < GIC_FIRST_SPI) {
		mmio_write32(gic->rd_base + GICR_ICENABLER0, bit);
		wait_clear(gic->rd_base + GICR_CTLR, GICR_CTLR_RWP);
	} else {
		mmio_write32(gic->dist_base + GICD_ICENABLER + (irq / IRQS_PER_WORD) * 4, bit);
		wait_clear(gic->dist_base + GICD_CTLR, GICD_CTLR_RWP);
	}
}

u32 gicv3_ack(void)
{
	u64 v;

	read_sysreg(ICC_IAR1_EL1, v);
	__asm__ volatile("dsb sy" : : : "memory");
	return (u32)(v & ICC_IAR_INTID_MASK);
}

void gicv3_eoi(u32 intid)
{
	write_sysreg(ICC_EOIR1_EL1, intid);
	isb();
}

void gicv3_set_pending(const struct gicv3 *gic, u32 irq)
{
	u32 bit = 1u << (irq % IRQS_PER_WORD);

	if (irq < GIC_FIRST_SPI)
		mmio_write32(gic->rd_base + GICR_ISPENDR0, bit);
	else
		mmio_write32(gic->dist_base + GICD_ISPENDR + (irq / IRQS_PER_WORD) * 4, bit);
}

void gicv3_send_sgi_self(u32 sgi)
{
	u64 m = mpidr();
	/* Target list bit Aff0 of this core, in its Aff3.Aff2.Aff1 cluster (12.2.23). */
	u64 v = (1ull << (m & 0xf)) | (((m >> 8) & 0xff) << ICC_SGI1R_AFF1) |
		((u64)(sgi & 0xf) << ICC_SGI1R_INTID) | (((m >> 16) & 0xff) << ICC_SGI1R_AFF2) |
		(((m >> MPIDR_AFF3_SHIFT) & 0xff) << ICC_SGI1R_AFF3);

	mmio_barrier();
	write_sysreg(ICC_SGI1R_EL1, v);
	isb();
}
