/*
 * Project: OS-001
 * Date: 2026-11-25
 * Authors: kwan, oda, sokpheng001
 *
 * QEMU virt board constants. Addresses match the Device Tree QEMU generates
 * for the virt machine (node /pl011@9000000).
 */

#ifndef OS001_BOARD_H
#define OS001_BOARD_H

#define BOARD_NAME "qemu-virt"

/*
 * Device registers: GIC, UART, RTC, GPIO, virtio-mmio and the PCIe windows all sit
 * between 128 MiB and the start of RAM at 1 GiB in QEMU's virt memory map (QEMU
 * documentation, "arm virt" machine; the base addresses in its Device Tree).
 */
#define BOARD_MMIO_BASE 0x08000000ul
#define BOARD_MMIO_SIZE 0x38000000ul

/* Screen mode asked of QEMU's ramfb display. */
#define BOARD_SCREEN_WIDTH  1024u
#define BOARD_SCREEN_HEIGHT 768u

/* PL011 UART0 */
#define BOARD_UART_BASE	    0x09000000ul
#define BOARD_UART_CLOCK_HZ 24000000u /* apb-pclk "clk24mhz" in QEMU's Device Tree */

/* GICv2 (QEMU virt default, gic-version=2): node /intc@8000000 in QEMU's Device Tree. */
#define BOARD_GICD_BASE 0x08000000ul
#define BOARD_GICC_BASE 0x08010000ul

/* GICv3 (gic-version=3): the same distributor, redistributors from 0x080a0000. */
#define BOARD_GICR_BASE 0x080a0000ul

/*
 * EL1 non-secure physical timer: PPI 14, GIC interrupt ID 30. This assignment is
 * the one Arm recommends for the generic timer (Arm Server Base System Architecture)
 * and the one the board's Device Tree uses.
 */
#define BOARD_TIMER_IRQ 30u

/* QEMU virt has 32 virtio-mmio slots (nodes /virtio_mmio@a000000 and up). */
#define BOARD_VIRTIO_MAX 32

/*
 * GIC interrupt specifiers in the Device Tree are <type number flags> (Linux kernel
 * binding "arm,gic", Documentation/devicetree/bindings/interrupt-controller): type 0
 * is an SPI, numbered from interrupt 32; type 1 a PPI, numbered from 16.
 */
#define BOARD_DT_IRQ_SPI    0u
#define BOARD_DT_IRQ_PPI    1u
#define BOARD_GIC_FIRST_SPI 32u
#define BOARD_GIC_FIRST_PPI 16u

#endif /* OS001_BOARD_H */
