/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Linker script for the x86_64 kernel: linked and loaded at physical 2 MiB (the UEFI
 * loader asks the firmware for exactly these pages), each part page-aligned so the page
 * tables (arch/x86_64/mmu.c) give each its own permissions: code read-only and
 * executable, constants read-only, data and stack writable but never executable. The
 * page below the boot stack is left unmapped, so a stack overflow faults.
 */

OUTPUT_FORMAT("elf64-x86-64")
ENTRY(_start)

KERNEL_PHYS_BASE = 0x200000;

SECTIONS
{
	. = KERNEL_PHYS_BASE;
	kernel_start = .;

	.text : ALIGN(4096) {
		*(.text.entry)
		*(.text .text.*)
	}

	.rodata : ALIGN(4096) {
		kernel_rodata_start = .;
		*(.rodata .rodata.*)
	}

	.data : ALIGN(4096) {
		kernel_data_start = .;
		*(.data .data.*)
	}

	.bss : ALIGN(4096) {
		*(.bss .bss.*)
		*(COMMON)
	}

	.stack (NOLOAD) : ALIGN(4096) {
		boot_stack_guard = .;
		. += 4096;
		boot_stack_bottom = .;
		*(.stack)
		boot_stack_top = .;
	}

	. = ALIGN(4096);
	kernel_end = .;

	/DISCARD/ : {
		*(.comment)
		*(.note .note.*)
		*(.eh_frame .eh_frame_hdr)
	}
}
