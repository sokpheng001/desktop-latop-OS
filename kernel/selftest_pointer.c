/*
 * Project: Wyrm OS
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * Pointer self-test (make KERNEL_TEST=pointer): tests/boot_test.sh moves the mouse and
 * presses its buttons through QEMU once this prints that it is ready; the position at
 * each press is printed, so the test can check every movement and the edge of the
 * screen went through the driver and the pointer layer.
 */

#include "arch.h"
#include "lib/kprintf.h"
#include "pointer.h"
#include "selftest.h"
#include "time.h"

#if defined(KERNEL_TEST_POINTER)
/* Presses the test makes, and how long to wait for them. */
#define SELFTEST_POINTER_PRESSES 2u
#define SELFTEST_POINTER_WAIT_MS 15000u

void selftest_pointer(void)
{
	struct pointer_state s;
	u32 seen = 0;
	u64 start = time_uptime_ms();

	pointer_get(&s);
	kprintf("Self-test: pointer ready at %u,%u\n", s.x, s.y);
	while (seen < SELFTEST_POINTER_PRESSES &&
	       time_uptime_ms() - start < SELFTEST_POINTER_WAIT_MS) {
		arch_wait_for_interrupt();
		pointer_get(&s);
		/* each new press, with the buttons held and the position at that moment */
		for (; seen < s.presses && seen < SELFTEST_POINTER_PRESSES; seen++)
			kprintf("Self-test: pointer press %u at %u,%u, buttons %x\n", seen + 1, s.x,
				s.y, s.buttons);
	}
	if (seen == SELFTEST_POINTER_PRESSES)
		kprintf("Self-test: pointer done\n");
	else
		kprintf("Self-test: pointer FAILED (%u of %u presses within %u ms)\n", seen,
			SELFTEST_POINTER_PRESSES, SELFTEST_POINTER_WAIT_MS);
}
#endif
