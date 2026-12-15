/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Memory-mapped I/O accessors. All hardware registers are read and written
 * through these helpers so that every device access is visible and ordered.
 */

#ifndef OS001_MMIO_H
#define OS001_MMIO_H

#include "compiler.h"
#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Each access goes through a volatile pointer, so the compiler emits exactly one
 * load or store of the given width and never merges, splits or removes it.
 * Device memory (Arm ARM, "Device memory" attribute types) keeps accesses to the
 * same device in program order; use the barriers below when ordering against
 * normal memory (e.g. DMA buffers) or across devices matters.
 *
 * On AArch64 each access is one LDR or STR with a plain register address, written
 * out here rather than left to the compiler, which may pick a form with write-back
 * (post- or pre-indexed) or a pair. In a virtual machine (KVM, Apple's hypervisor,
 * as UTM and Parallels use) the device is emulated: the hypervisor learns what the
 * trapped access was only from the syndrome, which the processor fills in
 * (ESR_EL2.ISV set) only for a single general-register load or store without
 * write-back (Arm ARM DDI 0487, D17.2.37, "ISS encoding for an exception from a
 * Data Abort"). Any other form cannot be emulated, and the virtual machine stops.
 */

#if defined(__aarch64__)
#define MMIO_READ(name, type, insn, reg)                                                           \
	static inline type name(uptr addr)                                                         \
	{                                                                                          \
		u64 v;                                                                             \
		__asm__ volatile(insn " %" reg "0, [%1]" : "=r"(v) : "r"(addr) : "memory");        \
		return (type)v;                                                                    \
	}
#define MMIO_WRITE(name, type, insn, reg)                                                          \
	static inline void name(uptr addr, type val)                                               \
	{                                                                                          \
		__asm__ volatile(insn " %" reg "0, [%1]"                                           \
				 :                                                                 \
				 : "rZ"((u64)val), "r"(addr)                                       \
				 : "memory");                                                      \
	}
MMIO_READ(mmio_read8, u8, "ldrb", "w")
MMIO_READ(mmio_read16, u16, "ldrh", "w")
MMIO_READ(mmio_read32, u32, "ldr", "w")
MMIO_READ(mmio_read64, u64, "ldr", "x")
MMIO_WRITE(mmio_write8, u8, "strb", "w")
MMIO_WRITE(mmio_write16, u16, "strh", "w")
MMIO_WRITE(mmio_write32, u32, "str", "w")
MMIO_WRITE(mmio_write64, u64, "str", "x")
#undef MMIO_READ
#undef MMIO_WRITE
#else
static inline u8 mmio_read8(uptr addr)
{
	return *(volatile u8 *)addr;
}

static inline u16 mmio_read16(uptr addr)
{
	return *(volatile u16 *)addr;
}

static inline u32 mmio_read32(uptr addr)
{
	return *(volatile u32 *)addr;
}

static inline u64 mmio_read64(uptr addr)
{
	return *(volatile u64 *)addr;
}

static inline void mmio_write8(uptr addr, u8 val)
{
	*(volatile u8 *)addr = val;
}

static inline void mmio_write16(uptr addr, u16 val)
{
	*(volatile u16 *)addr = val;
}

static inline void mmio_write32(uptr addr, u32 val)
{
	*(volatile u32 *)addr = val;
}

static inline void mmio_write64(uptr addr, u64 val)
{
	*(volatile u64 *)addr = val;
}
#endif

/* Full-system data synchronization barrier: all earlier accesses complete first. */
static inline void mmio_barrier(void)
{
#if defined(__x86_64__)
	__asm__ volatile("mfence" ::: "memory");
#else
	__asm__ volatile("dsb sy" ::: "memory");
#endif
}

/* Orders earlier memory accesses before later ones, without waiting for completion. On
 * x86_64 the processor already keeps device accesses in program order with other loads
 * and stores (Intel SDM vol. 3A, 8.2.2 and 11.3), so only the compiler is held back. */
static inline void mmio_order(void)
{
#if defined(__x86_64__)
	__asm__ volatile("" ::: "memory");
#else
	__asm__ volatile("dmb sy" ::: "memory");
#endif
}

#endif /* !__ASSEMBLY__ */

#endif /* OS001_MMIO_H */
