/*
 * Project: OS-001
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * Arm GICv3 driver (drivers/gicv3/gicv3.c): distributor, this core's redistributor and
 * the system-register CPU interface, as ARM laptops and servers have.
 */

#ifndef OS001_DRIVERS_GICV3_H
#define OS001_DRIVERS_GICV3_H

#include "types.h"

#ifndef __ASSEMBLY__

struct gicv3 {
	uptr dist_base;	  /* Distributor (GICD_*) registers */
	uptr redist_base; /* start of the redistributor frames (GICR_*), one pair per core */
	uptr rd_base;	  /* this core's redistributor, found by gicv3_init */
};

/*
 * The GIC architecture version of the distributor at dist_base: 2, 3 or 4 from its
 * peripheral ID (ArchRev), 0 if it gives none. Safe on GICv2 and GICv3 distributors.
 */
u32 gic_arch_version(uptr dist_base);

/*
 * Find this core's redistributor, wake it, and set up the distributor, the
 * redistributor and the CPU interface: every interrupt starts disabled, in group 1 (the
 * group the kernel takes), SPIs routed to this core. False if no redistributor matches.
 */
bool gicv3_init(struct gicv3 *gic);
u32 gicv3_num_irqs(const struct gicv3 *gic);
void gicv3_enable(const struct gicv3 *gic, u32 irq);
void gicv3_disable(const struct gicv3 *gic, u32 irq);

/* Acknowledge the highest-priority pending interrupt (ICC_IAR1_EL1); its INTID. */
u32 gicv3_ack(void);
/* End of interrupt for the INTID gicv3_ack returned (ICC_EOIR1_EL1). */
void gicv3_eoi(u32 intid);

/* Mark a PPI or SPI pending from software; not for SGIs. */
void gicv3_set_pending(const struct gicv3 *gic, u32 irq);

/* Send software-generated interrupt sgi (0-15) to this core only (ICC_SGI1R_EL1). */
void gicv3_send_sgi_self(u32 sgi);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_DRIVERS_GICV3_H */
