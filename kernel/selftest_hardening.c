/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * Self-tests of the kernel's self-protection, shared by every architecture. Each one
 * makes the mistake the protection is there for, and must end in its report:
 *   smash  (make KERNEL_TEST=smash): a buffer overflow on the stack must be caught by
 *          the stack canary (kernel/hardening.c) before the function returns.
 *   heapsmash (make KERNEL_TEST=heapsmash): a heap buffer overflow into a freed block
 *          must be caught when that block is handed out again (kernel/heap.c).
 *   kstack (make KERNEL_TEST=kstack): a thread that runs past the end of its stack must
 *          be caught by the end-of-stack check (kernel/thread.c).
 */

#include "arch.h"
#include "compiler.h"
#include "heap.h"
#include "lib/kprintf.h"
#include "selftest.h"
#include "thread.h"

#if defined(KERNEL_TEST_SMASH)
/* Bytes written into a 16-byte buffer: enough to reach the canary and beyond. */
#define SMASH_BYTES 64u

/* Writes past the end of its local buffer, as a missing length check would. */
ATTR_NOINLINE static void smash(void)
{
	char buf[16];
	usize n = SMASH_BYTES;

	HIDE_VALUE(n); /* so the compiler cannot see the overflow and refuse to build it */
	for (usize i = 0; i < n; i++)
		((volatile char *)buf)[i] = 'A';
}

void selftest_smash(void)
{
	kprintf("Self-test: overflowing a 16-byte stack buffer by %u bytes\n", SMASH_BYTES - 16u);
	smash();
	kprintf("Self-test: smash FAILED (the overflow was not caught)\n");
}
#endif

#if defined(KERNEL_TEST_HEAPSMASH)
/* Payload of a 64-byte block (class 64 less its 16-byte header). */
#define HEAPSMASH_BYTES 48u

void selftest_heapsmash(void)
{
	/* Blocks of one class come from one page, handed out from the top down, so the
	 * second block normally lies right below the first. */
	u8 *upper = kmalloc(HEAPSMASH_BYTES);
	u8 *lower = kmalloc(HEAPSMASH_BYTES);
	usize n = HEAPSMASH_BYTES + HEAP_ALIGN; /* the payload, then upper's header */

	if (!upper || !lower || lower + HEAPSMASH_BYTES + HEAP_ALIGN != upper) {
		kprintf("Self-test: heapsmash FAILED (blocks %p and %p are not neighbours)\n",
			(void *)lower, (void *)upper);
		return;
	}
	kprintf("Self-test: overflowing a 48-byte heap block into its freed neighbour\n");
	kfree(upper);
	HIDE_VALUE(n);
	for (usize i = 0; i < n; i++)
		((volatile u8 *)lower)[i] = 'A';
	(void)kmalloc(HEAPSMASH_BYTES); /* would hand out upper: must halt instead */
	kprintf("Self-test: heapsmash FAILED (the damaged block was handed out)\n");
}
#endif

#if defined(KERNEL_TEST_KSTACK)
/* Each call holds this much on the stack, so the recursion walks down in small steps. */
#define KSTACK_FRAME_BYTES 32u

/* Recurse until this frame's buffer lies in the end-of-stack marker, writing every
 * frame, then let another thread run: the scheduler must notice. */
ATTR_NOINLINE static void dive(uptr stack_end, u32 depth)
{
	volatile u8 buf[KSTACK_FRAME_BYTES];

	for (usize i = 0; i < sizeof(buf); i++)
		buf[i] = 0xaa;
	if ((uptr)buf >= stack_end)
		dive(stack_end, depth + 1);
	else
		thread_yield();
	buf[0] = (u8)depth; /* keeps this a real call, not a tail call */
}

static void deep_thread(void *arg)
{
	(void)arg;
	/* No interrupt frame may land below the stack while it is this full. */
	arch_irq_disable();
	dive((uptr)thread_current()->stack + THREAD_STACK_END_BYTES, 0);
	kprintf("Self-test: kstack FAILED (the overflow was not caught)\n");
}

void selftest_kstack(void)
{
	kprintf("Self-test: a thread recursing past the end of its stack\n");
	if (!thread_create("deep", deep_thread, NULL)) {
		kprintf("Self-test: kstack FAILED (cannot create the thread)\n");
		return;
	}
	for (;;)
		thread_yield();
}
#endif
