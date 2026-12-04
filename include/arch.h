/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * Architecture interface: CPU-level queries and operations the core kernel may use
 * without knowing the architecture. Implemented in arch/<arch>/.
 */

#ifndef OS001_ARCH_H
#define OS001_ARCH_H

#ifndef __ASSEMBLY__

#include "compiler.h"
#include "types.h"

/* Memory types the MMU can map a range as. */
enum arch_mem_type {
	ARCH_MEM_NORMAL,      /* RAM: cached, read/write, never executed */
	ARCH_MEM_TEXT,	      /* kernel code: cached, read-only, executable */
	ARCH_MEM_RODATA,      /* kernel constants: cached, read-only, never executed */
	ARCH_MEM_DEVICE,      /* device registers: uncached, strictly ordered, never executed */
	ARCH_MEM_FRAMEBUFFER, /* screen memory: uncached, writes combined, never executed */
};

struct arch_mem_map {
	u64 base;
	u64 size;
	enum arch_mem_type type;
};

/*
 * Build page tables that map each range at its own physical address (identity map),
 * then turn on the MMU and caches. Ranges must not overlap. Nothing else is mapped,
 * so any other access faults; no range is both writable and executable. Returns the number of 4 KB
 * table pages used, or -1 (MMU left off) if a range is outside the virtual address space or out of
 * memory for tables.
 */
int arch_mmu_init(const struct arch_mem_map *maps, int n);

/*
 * Threads. A thread that is not running is fully described by its saved stack pointer.
 * arch_context_init prepares a fresh stack so that the first switch to it calls
 * start(arg) (start must never return) and returns the stack pointer to switch to.
 * arch_context_switch saves the running thread's stack pointer in *save_sp and
 * resumes the thread whose saved stack pointer is new_sp.
 */
uptr arch_context_init(uptr stack_top, void (*start)(void *), void *arg);
void arch_context_switch(uptr *save_sp, uptr new_sp);

/* User (EL0) page permissions. The kernel never executes user pages. */
enum arch_user_perm {
	ARCH_USER_CODE, /* user: read and execute; kernel: read */
	ARCH_USER_DATA, /* user and kernel: read and write; never executed */
};

/*
 * Address spaces. A space is the kernel's mappings plus a process's own user pages,
 * identified by an address space ID (1..ARCH_MAX_ASID) so switching between spaces
 * needs no TLB flush. 0 stands for the kernel's own space (no user pages).
 */
#define ARCH_MAX_ASID 255u

/* A new space with only the kernel mapped, or 0 if out of memory or asid is invalid. */
uptr arch_mmu_space_create(u32 asid);

/* Free a space's own page tables and flush its ASID. Its pages must be unmapped first. */
void arch_mmu_space_destroy(uptr space);

/* Make space (0: the kernel's) the current one on this core. */
void arch_mmu_switch(uptr space);

/* Map one 4 KB page of physical memory at user address va in space (both page-aligned). */
bool arch_mmu_map_user(uptr space, u64 va, u64 pa, enum arch_user_perm perm);

/* Remove the user mapping at va from space and flush it from the TLB. */
void arch_mmu_unmap_user(uptr space, u64 va);

/*
 * Map [base, base + size) into the kernel's identity map after the MMU is on, as type.
 * Only before the first address space is created (spaces copy the kernel's mappings
 * when they are made). Returns false, mapping nothing, if any page of the range is
 * already mapped, the range is outside the address space or a space exists; also
 * false if page tables run out (part of the range may then be mapped).
 */
bool arch_mmu_map_kernel(u64 base, u64 size, enum arch_mem_type type);

/*
 * Write back and invalidate the data cache lines of [addr, addr + len), so a device
 * that does not snoop the caches sees what the CPU wrote and the CPU then reads what
 * the device wrote.
 */
void arch_dcache_flush(uptr addr, usize len);

/* Make len bytes of code just written at kernel address addr safe to execute. */
void arch_sync_icache(uptr addr, usize len);

/*
 * Leave the kernel: continue at entry in user mode (EL0) on the user stack sp, with
 * interrupts enabled and arg in the first argument register; every other register is
 * zero. The thread comes back into the kernel only through exceptions.
 */
void arch_enter_user(uptr entry, uptr sp, u64 arg) ATTR_NORETURN;

/*
 * The kernel stack the CPU switches to when a user program running on this thread
 * enters the kernel (x86_64: TSS.RSP0 and the system call stack; AArch64 needs nothing,
 * as SP_EL1 is the thread's own stack). Called on every thread switch, with the top of
 * the next thread's kernel stack, or 0 for a thread that never runs user code.
 */
void arch_set_kernel_stack(uptr top);

/*
 * Bracket every kernel access to user memory (after the range check): on x86_64 with
 * SMAP, the kernel cannot touch user pages outside such a bracket.
 */
void arch_user_access_begin(void);
void arch_user_access_end(void);

/*
 * Whether user programs may run on this CPU. False, with the reason in *why, if the CPU
 * is affected by a flaw the kernel does not defend against yet, such as Meltdown
 * (rogue data cache load) without kernel page-table isolation.
 */
bool arch_user_allowed(const char **why);

/* Virtual address bits the MMU translates (the size of the address space). */
unsigned int arch_mmu_va_bits(void);

/* Install the exception vectors. Call first in kernel_main. */
void arch_exception_init(void);

/* Unmask / mask IRQs on this core. */
void arch_irq_enable(void);
void arch_irq_disable(void);

/* Mask IRQs and return the previous mask state, for arch_irq_restore. */
unsigned long arch_irq_save(void);
void arch_irq_restore(unsigned long flags);

/* Sleep until an interrupt is pending (it may be masked). */
void arch_wait_for_interrupt(void);

/* Stop this core for good, with interrupts masked. */
void arch_halt(void) ATTR_NORETURN;

/* Exception (privilege) level the kernel runs at: 1 for a normal kernel on AArch64. */
unsigned int arch_current_el(void);

/*
 * A random value for secrets chosen at boot, such as the stack canary. Sets *source to
 * what it came from: the CPU's random number instruction if it has one, else the cycle
 * counter ("counter (weak)"), which an attacker may be able to guess.
 */
u64 arch_random_seed(const char **source);

/*
 * One 64-bit value from the CPU's random number instruction, for seeding the kernel's
 * random number generator (kernel/random_seed.c): the full-entropy form where the CPU
 * has one (RDSEED, RNDRRS), else the generator form (RDRAND, RNDR). Sets *source to its
 * name. Returns false if the CPU has none or it gave no value after a few tries.
 */
bool arch_random_strong(u64 *value, const char **source);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_H */
