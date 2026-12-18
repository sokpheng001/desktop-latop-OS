/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * User mode on x86_64: system calls through SYSCALL (Intel SDM Vol. 2B, SYSCALL; Vol. 3A,
 * 5.8.8), the kernel stack for entries from ring 3, SMAP brackets for the kernel's
 * accesses to user memory, and the check that the CPU is not open to Meltdown.
 *
 * System call convention (as the System V AMD64 ABI's kernel interface): number in RAX,
 * arguments in RDI, RSI, RDX, R10, R8, R9, result in RAX; calls with more results also
 * return them in RSI and RDX. SYSCALL itself overwrites RCX and R11.
 */

#include "arch.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/mem.h"
#include "user.h"

#define MSR_EFER	      0xc0000080u
#define MSR_STAR	      0xc0000081u
#define MSR_LSTAR	      0xc0000082u
#define MSR_FMASK	      0xc0000084u
#define MSR_ARCH_CAPABILITIES 0x10au
#define EFER_SCE	      (1ull << 0)
#define ARCH_CAP_RDCL_NO      (1ull << 0) /* not affected by rogue data cache load */
#define CPUID_7_EDX_ARCH_CAP  (1u << 29)

/* RFLAGS bits (Intel SDM Vol. 1, 3.4.3). */
#define RFLAGS_CF   (1ull << 0)
#define RFLAGS_PF   (1ull << 2)
#define RFLAGS_AF   (1ull << 4)
#define RFLAGS_ZF   (1ull << 6)
#define RFLAGS_SF   (1ull << 7)
#define RFLAGS_TF   (1ull << 8)
#define RFLAGS_IF   (1ull << 9)
#define RFLAGS_DF   (1ull << 10)
#define RFLAGS_OF   (1ull << 11)
#define RFLAGS_IOPL (3ull << 12)
#define RFLAGS_NT   (1ull << 14)
#define RFLAGS_AC   (1ull << 18)

/*
 * Cleared on SYSCALL: interrupts stay off until the kernel stack is in place; no single
 * stepping or nested-task state; DF clear as the ABI expects; and AC clear, else a
 * program could set it and switch SMAP off for the kernel.
 */
#define SYSCALL_MASK (RFLAGS_IF | RFLAGS_TF | RFLAGS_DF | RFLAGS_NT | RFLAGS_AC | RFLAGS_IOPL)

/* The only flags a program keeps across a system call: the arithmetic ones. */
#define USER_FLAGS (RFLAGS_CF | RFLAGS_PF | RFLAGS_AF | RFLAGS_ZF | RFLAGS_SF | RFLAGS_OF)

extern char x86_syscall_entry[];

/* Used by x86_syscall_entry (arch/x86_64/vectors.S). */
u64 x86_syscall_kernel_rsp;
u64 x86_syscall_user_rsp;

static u64 rdmsr(u32 msr)
{
	u32 lo, hi;

	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return (u64)hi << 32 | lo;
}

static void wrmsr(u32 msr, u64 v)
{
	__asm__ volatile("wrmsr" : : "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)));
}

static void cpuid(u32 leaf, u32 sub, u32 r[4])
{
	__asm__ volatile("cpuid"
			 : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3])
			 : "a"(leaf), "c"(sub));
}

void x86_syscall_init(void)
{
	/* STAR[47:32]: SYSCALL loads CS from it and SS from it + 8 (kernel code, data). */
	wrmsr(MSR_STAR, (u64)X86_SEL_KERNEL_CODE << 32);
	wrmsr(MSR_LSTAR, (u64)(uptr)x86_syscall_entry);
	wrmsr(MSR_FMASK, SYSCALL_MASK);
	wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_SCE);
}

void arch_set_kernel_stack(uptr top)
{
	if (!top)
		return; /* a kernel-only thread: it never enters from ring 3 */
	x86_tss_set_rsp0(top);
	x86_syscall_kernel_rsp = top;
}

void arch_user_access_begin(void)
{
	if (x86_mmu_smap_on())
		__asm__ volatile("stac" ::: "memory");
}

void arch_user_access_end(void)
{
	if (x86_mmu_smap_on())
		__asm__ volatile("clac" ::: "memory");
}

/* x86 keeps instruction fetches coherent with stores; the IRETQ into the program is a
 * serialising instruction (Intel SDM Vol. 3A, 9.1.3 and 11.6). */
void arch_sync_icache(uptr addr, usize len)
{
	(void)addr;
	(void)len;
}

/*
 * User pages share the page tables with the kernel (supervisor-only), which Meltdown
 * (rogue data cache load) lets a program read on affected CPUs. Until the kernel has
 * page-table isolation, programs run only where the CPU is known not to be affected:
 * AMD processors, and Intel processors that report RDCL_NO. Anything else is refused.
 */
bool arch_user_allowed(const char **why)
{
	u32 r[4];
	char vendor[13];

	cpuid(0, 0, r);
	for (int i = 0; i < 4; i++) {
		vendor[i] = (char)(r[1] >> (8 * i));
		vendor[4 + i] = (char)(r[3] >> (8 * i));
		vendor[8 + i] = (char)(r[2] >> (8 * i));
	}
	vendor[12] = '\0';

	bool amd = true, intel = true;

	for (int i = 0; i < 12; i++) {
		amd = amd && vendor[i] == "AuthenticAMD"[i];
		intel = intel && vendor[i] == "GenuineIntel"[i];
	}
	if (amd) {
		*why = "AMD processor, not affected by Meltdown";
		return true;
	}
	if (intel && r[0] >= 7) {
		cpuid(7, 0, r);
		if ((r[3] & CPUID_7_EDX_ARCH_CAP) &&
		    (rdmsr(MSR_ARCH_CAPABILITIES) & ARCH_CAP_RDCL_NO)) {
			*why = "Intel processor reporting RDCL_NO, not affected by Meltdown";
			return true;
		}
	}
	*why = "the processor may be affected by Meltdown, and kernel page-table isolation "
	       "is not implemented yet";
	return false;
}

/* A system call from ring 3: frame was built by x86_syscall_entry. */
void x86_syscall(struct x86_frame *frame)
{
	u64 args[6] = {frame->rdi, frame->rsi, frame->rdx, frame->r10, frame->r8, frame->r9};

	frame->rax = (u64)user_syscall(frame->rax, args);
	frame->rsi = args[1];
	frame->rdx = args[2];
	/* Back to ring 3 with interrupts on and only the arithmetic flags kept. */
	frame->rflags = (frame->rflags & USER_FLAGS) | X86_USER_RFLAGS;
	frame->cs = X86_SEL_USER_CODE | 3;
	frame->ss = X86_SEL_USER_DATA | 3;
}

void x86_user_exception(struct x86_frame *frame, const char *what, u64 addr)
{
	user_kill(what, (uptr)frame->rip, (uptr)addr);
}
