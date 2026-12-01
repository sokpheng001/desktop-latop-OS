/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * x86 port I/O: the IN and OUT instructions (Intel SDM, Volume 2).
 */

#ifndef OS001_ARCH_X86_64_IO_H
#define OS001_ARCH_X86_64_IO_H

#include "types.h"

#ifndef __ASSEMBLY__

static inline void outb(u16 port, u8 v)
{
	__asm__ volatile("outb %0, %1" ::"a"(v), "Nd"(port));
}

static inline u8 inb(u16 port)
{
	u8 v;

	__asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
	return v;
}

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_IO_H */
