/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * kernel_main: architecture-independent kernel entry after early boot.
 */

#include "acpi.h"
#include "arch.h"
#include "block.h"
#include "boot_info.h"
#include "console.h"
#include "exec.h"
#include "fb.h"
#include "fbcon.h"
#include "fs/fat32.h"
#include "hal.h"
#include "hardening.h"
#include "heap.h"
#include "kernel.h"
#include "lib/kprintf.h"
#include "mem.h"
#include "perm.h"
#include "random.h"
#include "selftest.h"
#include "shell.h"
#include "thread.h"
#include "time.h"
#include "version.h"
#include "vm.h"

/* Image bounds from the linker script (arch/aarch64/kernel.ld). */
extern char kernel_start[];
extern char kernel_end[];

/* The file system on the first disk, if it holds one. */
static struct fat32 boot_fs;
static bool boot_fs_mounted;

/* The program started from the boot disk once the kernel is up. */
#define FIRST_PROGRAM "HELLO.BIN"

static void mount_boot_disk(void)
{
	const struct block_dev *d = block_get(0);

	if (!d)
		return;
	boot_fs_mounted = fat32_mount(&boot_fs, d) == 0;
	if (boot_fs_mounted)
		kprintf("FS:     FAT32 volume \"%s\" on %s\n", boot_fs.label, d->name);
	else
		kprintf("FS:     no FAT32 volume on %s\n", d->name);
}

#if !defined(KERNEL_SELFTEST)
/* Load the first program from the boot disk and run it, allowed to print only, then
 * wait for it to end so its output comes before the shell's. The line naming it is
 * printed before the program exists: once started, it may run (and print) at any tick.
 * Self-test kernels leave this and the shell out: they measure threads and memory
 * themselves. */
static void run_first_program(void)
{
	struct user_proc *p = NULL;

	if (!boot_fs_mounted) {
		kprintf("Exec:   no %s started (no FAT32 volume)\n", FIRST_PROGRAM);
		return;
	}
	kprintf("Exec:   starting %s from %s\n", FIRST_PROGRAM, boot_fs.dev->name);
	p = exec_file(&boot_fs, FIRST_PROGRAM, 0, PERM_CONSOLE);
	if (!p) {
		kprintf("Exec:   %s did not run\n", FIRST_PROGRAM);
		return;
	}
	while (!p->exited)
		thread_yield();
	user_release(p);
}
#endif

/*
 * The screen the UEFI loader handed over, if the kernel can draw on it: a linear
 * framebuffer of 32-bit XRGB pixels. Taken before the board sets up a screen of its own,
 * which it then leaves alone (an ARM PC has only this one; on QEMU virt it is edk2's
 * ramfb screen).
 */
static void uefi_screen_init(void)
{
	static struct fb screen;
	const struct boot_info *bi = mem_boot_info();

	if (!bi || bi->fb.format == BOOT_FB_NONE)
		return;

	u64 base = bi->fb.base, size = (u64)bi->fb.stride * bi->fb.height;

	if (bi->fb.format != BOOT_FB_XRGB8888) {
		kprintf("Screen: the UEFI screen's pixel format is not supported\n");
		return;
	}
	if (!base || !bi->fb.width || !bi->fb.height ||
	    bi->fb.stride / FB_BYTES_PER_PIXEL < bi->fb.width || base + size < base) {
		kprintf("Screen: the UEFI screen is not valid\n");
		return;
	}
	/* In RAM it is mapped already; outside RAM it is device memory to map. */
	if (!mem_in_ram(base, size) && !vm_map_framebuffer((uptr)base, (usize)size)) {
		kprintf("Screen: the UEFI screen at %p cannot be mapped\n", (void *)(uptr)base);
		return;
	}
	screen.base = (uptr)base;
	screen.width = bi->fb.width;
	screen.height = bi->fb.height;
	screen.stride = bi->fb.stride;
	fb_register(&screen);
	kprintf("Screen: %ux%u from UEFI (GOP), 32-bit pixels at %p\n", screen.width, screen.height,
		(void *)screen.base);
}

/* How long the first tick may take: five periods at TIME_TICK_HZ (100 Hz). */
#define TICK_CHECK_MS	50u
#define TICK_CHECK_TEXT "50"

void kernel_main(uptr dtb, uptr boot_info)
{
	/* Before anything else, so every function that checks the stack canary sees one
	 * value from start to end. */
	const char *canary = hardening_init();

	/* First, so any fault from here on is reported instead of hanging silently. */
	arch_exception_init();
	hal_init();
	console_init();

	kprintf("\n%s %s\n", OS001_NAME, OS001_VERSION);
	kprintf("Board:  %s\n", hal_board_name());
	kprintf("EL:     %u\n", arch_current_el());
	kprintf("Kernel: %p - %p\n", (void *)kernel_start, (void *)kernel_end);
	if (dtb)
		kprintf("DTB:    %p\n", (void *)dtb);
	else
		kprintf("DTB:    not passed by the loader\n");
	mem_init(dtb, boot_info);
	vm_init();
	/* After the MMU: the Device Tree's seed is wiped in place, in mapped RAM. */
	random_init((void *)dtb, canary);
	heap_init();
	thread_init();
	acpi_tables_init();
	uefi_screen_init();
	hal_devices_init(dtb);
	if (fb_get()) {
		if (console_attach_screen(fb_get()))
			kprintf("Console: %ux%u characters on the screen\n",
				fb_get()->width / FBCON_CELL_W, fb_get()->height / FBCON_CELL_H);
		else
			kprintf("Console: cannot use the screen\n");
	}
	mount_boot_disk();
	kprintf("Hello from OS-001!\n");

	/* Each source is still disabled at the controller until a driver registers it. */
	time_init();
	arch_irq_enable();

	/*
	 * The first tick must arrive within a few periods: if not, the timer's interrupt
	 * number or the interrupt controller is wrong (say, from a firmware table), and
	 * nothing that sleeps would ever wake. Waits on the counter, not on interrupts.
	 */
	u64 start = time_uptime_ms();

	while (!time_ticks() && time_uptime_ms() - start < TICK_CHECK_MS)
		;
	kprintf("Timer:  %u Hz tick, counter %lu Hz, uptime %lu ms, %s\n", TIME_TICK_HZ,
		(unsigned long)hal_counter_freq(), (unsigned long)time_uptime_ms(),
		time_ticks() ? "ticking"
			     : "NO TICK within " TICK_CHECK_TEXT " ms: check the timer "
			       "interrupt");

	selftest_run();
#if !defined(KERNEL_SELFTEST)
	run_first_program();
	shell_run(boot_fs_mounted ? &boot_fs : NULL);
#else
	/* Nothing else to do: sleep until the next interrupt, forever. */
	for (;;)
		arch_wait_for_interrupt();
#endif
}
