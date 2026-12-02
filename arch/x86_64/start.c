/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * First C code of the x86_64 kernel: installs its own CPU tables, checks what the UEFI
 * loader handed over, reports it on COM1 through kprintf, starts the page allocator
 * over the usable RAM, and stops. Interrupts follow in the next steps of the port.
 */

#include "arch/x86_64/boot_info.h"
#include "arch/x86_64/cpu.h"
#include "arch/x86_64/mem.h"
#include "compiler.h"
#include "drivers/uart16550.h"
#include "lib/kprintf.h"
#include "selftest.h"
#include "version.h"

#define COM1 UART16550_COM1

static void serial_sink(char c, void *ctx)
{
	(void)ctx;
	if (c == '\n')
		uart16550_putc(COM1, '\r');
	uart16550_putc(COM1, c);
}

static const char *const region_names[] = {
    [BOOT_MEM_USABLE] = "usable",
    [BOOT_MEM_LOADER] = "kernel and loader",
    [BOOT_MEM_ACPI_RECLAIM] = "ACPI tables",
    [BOOT_MEM_ACPI_NVS] = "ACPI firmware",
    [BOOT_MEM_RESERVED] = "reserved",
};

#if defined(KERNEL_TEST_RODATA)
/* A kernel constant: mapped read-only, so writing it must fault. */
static const u32 selftest_const = 1;
#endif
#if defined(KERNEL_TEST_NX)
/* A RET instruction (0xc3) in writable data, which must never run. */
static u8 selftest_code[1] = {0xc3};
#endif
#if defined(KERNEL_TEST_GUARD)
extern char boot_stack_bottom[];
#endif

void x86_start(const struct boot_info *bi) ATTR_NORETURN;

void x86_start(const struct boot_info *bi)
{
	uart16550_init(COM1);
	kprintf_set_output(serial_sink, NULL);
	kprintf("\n%s %s\n", OS001_NAME, OS001_VERSION);
	kprintf("Board:  pc (x86_64, UEFI)\n");
	x86_cpu_init();
	kprintf("CPU:    own GDT, TSS and IDT loaded; CPU exceptions are reported\n");

	if (!bi || bi->magic != BOOT_INFO_MAGIC || bi->nregions > BOOT_INFO_MAX_REGIONS) {
		kprintf("Boot:   no valid boot information from the loader, halting\n");
		for (;;)
			__asm__ volatile("cli; hlt");
	}
	kprintf("Kernel: %p - %p\n", (void *)bi->kernel_base, (void *)bi->kernel_end);

	u64 usable = 0, total = 0;
	u32 nusable = 0;

	for (u32 i = 0; i < bi->nregions; i++) {
		const struct boot_mem_region *r = &bi->regions[i];

		total += r->size;
		if (r->type == BOOT_MEM_USABLE) {
			usable += r->size;
			nusable++;
		}
	}
	kprintf("RAM:    %lu MiB usable in %u regions (memory map: %u regions, %lu MiB)\n",
		(unsigned long)(usable >> 20), nusable, bi->nregions, (unsigned long)(total >> 20));
	/* The rest, one line per type (a real PC has dozens of small regions). */
	for (u32 type = BOOT_MEM_LOADER; type <= BOOT_MEM_RESERVED; type++) {
		u64 bytes = 0;
		u32 n = 0;

		for (u32 i = 0; i < bi->nregions; i++)
			if (bi->regions[i].type == type) {
				bytes += bi->regions[i].size;
				n++;
			}
		if (n)
			kprintf("        %s: %lu KiB in %u region%s\n", region_names[type],
				(unsigned long)(bytes >> 10), n, n == 1 ? "" : "s");
	}
	if (bi->fb.format != BOOT_FB_NONE)
		kprintf("Screen: %ux%u, 32-bit %s pixels at %p (from UEFI)\n", bi->fb.width,
			bi->fb.height, bi->fb.format == BOOT_FB_XRGB8888 ? "XRGB" : "XBGR",
			(void *)bi->fb.base);
	else
		kprintf("Screen: none from UEFI\n");
	x86_mem_init(bi);
	x86_mmu_init(bi);
	kprintf("Hello from OS-001 on x86_64!\n");
#if defined(KERNEL_TEST_PMM)
	selftest_pmm();
#elif defined(KERNEL_TEST_FAULT)
	/* Must end in the exception report, never return here. */
	kprintf("Self-test: triggering an invalid opcode exception\n");
	__asm__ volatile("ud2");
#elif defined(KERNEL_TEST_STACK)
	/*
	 * With a non-canonical stack pointer, the CPU cannot push the #UD frame (a #SS), nor
	 * the #SS frame: a double fault, which must be reported from its own IST stack.
	 */
	kprintf("Self-test: invalid opcode with a broken stack pointer\n");
	__asm__ volatile("movabsq $0x8000000000000000, %%rsp\n\tud2" : : : "memory");
#elif defined(KERNEL_TEST_RODATA)
	/* Must end in a page fault (protection violation, write) whose CR2 is this address. */
	uptr ro = (uptr)&selftest_const;

	HIDE_VALUE(ro);
	kprintf("Self-test: write to read-only data at %p\n", (void *)ro);
	*(volatile u32 *)ro = 2;
	kprintf("Self-test: rodata FAILED (the write did not fault)\n");
#elif defined(KERNEL_TEST_NX)
	/* Must end in a page fault (instruction fetch) whose CR2 is this address. */
	uptr code = (uptr)selftest_code;

	HIDE_VALUE(code);
	kprintf("Self-test: jump to data at %p\n", (void *)code);
	((void (*)(void))code)();
	kprintf("Self-test: nx FAILED (data ran as code)\n");
#elif defined(KERNEL_TEST_NULL)
	/* Page 0 is unmapped: must end in a page fault (not present) whose CR2 is 0. */
	uptr null = 0;

	HIDE_VALUE(null);
	kprintf("Self-test: load from NULL at %p\n", (void *)null);
	(void)*(volatile u32 *)null;
	kprintf("Self-test: null FAILED (the load did not fault)\n");
#elif defined(KERNEL_TEST_GUARD)
	/*
	 * A push just below the boot stack hits the unmapped guard page: a page fault, whose
	 * own frame cannot be pushed either, so a double fault reported from its IST stack.
	 */
	kprintf("Self-test: push below the boot stack, guard page at %p\n",
		(void *)((uptr)boot_stack_bottom - 4096));
	__asm__ volatile("movq %0, %%rsp\n\tpushq $0" : : "r"(boot_stack_bottom) : "memory");
	kprintf("Self-test: guard FAILED (the push did not fault)\n");
#endif
	for (;;)
		__asm__ volatile("cli; hlt");
}
