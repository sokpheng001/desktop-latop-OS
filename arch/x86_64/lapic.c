/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * Local APIC (Intel SDM Vol. 3A, chapter 11, "Advanced Programmable Interrupt Controller")
 * in xAPIC mode, through its memory-mapped registers. The legacy 8259A PICs are moved
 * away from the exception vectors and masked (Intel 8259A datasheet), and the 8254
 * timer's channel 2 (Intel 82C54 datasheet) is the reference for measuring the APIC timer
 * and the time-stamp counter.
 */

#include "arch/x86_64/io.h"
#include "arch/x86_64/lapic.h"
#include "arch/x86_64/mem.h"

/* Local APIC registers, offsets from its base (Intel SDM Vol. 3A, Table 11-1). */
#define LAPIC_ID	 0x020
#define LAPIC_VERSION	 0x030
#define LAPIC_TPR	 0x080
#define LAPIC_EOI	 0x0b0
#define LAPIC_SVR	 0x0f0
#define LAPIC_ICR_LOW	 0x300
#define LAPIC_ICR_HIGH	 0x310
#define LAPIC_LVT_TIMER	 0x320
#define LAPIC_LVT_LINT0	 0x350
#define LAPIC_LVT_LINT1	 0x360
#define LAPIC_LVT_ERROR	 0x370
#define LAPIC_TIMER_INIT 0x380
#define LAPIC_TIMER_CUR	 0x390
#define LAPIC_TIMER_DIV	 0x3e0
#define LAPIC_MMIO_SIZE	 0x1000

#define SVR_ENABLE	   (1u << 8)
#define LVT_MASKED	   (1u << 16)
#define LVT_TIMER_PERIODIC (1u << 17)
#define LVT_DELIVERY_NMI   (4u << 8)
#define TIMER_DIV_16	   0x3u /* divide configuration 0b0011 */
#define ICR_PENDING	   (1u << 12)
#define ICR_DEST_SELF	   (1u << 18)

/* IA32_APIC_BASE (Intel SDM Vol. 3A, 11.4.4): bit 11 enable, bit 10 x2APIC mode. */
#define MSR_APIC_BASE	  0x1bu
#define APIC_BASE_ENABLE  (1ull << 11)
#define APIC_BASE_X2APIC  (1ull << 10)
#define APIC_BASE_ADDRESS 0x000ffffffffff000ull
#define CPUID_1_EDX_APIC  (1u << 9)

/* 8259A pair: command and data ports, initialization words (8259A datasheet). */
#define PIC1_CMD	      0x20
#define PIC1_DATA	      0x21
#define PIC2_CMD	      0xa0
#define PIC2_DATA	      0xa1
#define PIC_ICW1_INIT_ICW4    0x11
#define PIC_ICW3_SLAVE_ON_IR2 0x04
#define PIC_ICW3_SLAVE_ID     0x02
#define PIC_ICW4_8086	      0x01

/* 8254 channel 2, gated through port 0x61 (bit 0 gate, bit 1 speaker, bit 5 output). */
#define PIT_HZ		1193182u
#define PIT_CH2		0x42
#define PIT_CMD		0x43
#define PIT_CH2_MODE0	0xb0 /* channel 2, low then high byte, mode 0, binary */
#define PORT_61		0x61
#define PORT_61_GATE2	0x01
#define PORT_61_SPEAKER 0x02
#define PORT_61_OUT2	0x20
#define CALIBRATE_MS	10u
/* Give up on the 8254 after this many polls (some newer PCs no longer have one). */
#define PIT_MAX_POLLS	10000000u

static volatile u32 *regs;
static u64 timer_hz;
static u64 tsc_hz;

static u32 rd(u32 off)
{
	return regs[off / 4];
}

static void wr(u32 off, u32 v)
{
	regs[off / 4] = v;
}

static u64 rdmsr(u32 msr)
{
	u32 lo, hi;

	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((u64)hi << 32) | lo;
}

static void wrmsr(u32 msr, u64 v)
{
	__asm__ volatile("wrmsr" : : "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)));
}

static u64 rdtsc(void)
{
	u32 lo, hi;

	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return ((u64)hi << 32) | lo;
}

/* Remap both PICs to LAPIC_VEC_PIC_FIRST.. (away from the CPU exceptions), then mask all. */
static void pic_disable(void)
{
	outb(PIC1_CMD, PIC_ICW1_INIT_ICW4);
	outb(PIC2_CMD, PIC_ICW1_INIT_ICW4);
	outb(PIC1_DATA, LAPIC_VEC_PIC_FIRST);
	outb(PIC2_DATA, LAPIC_VEC_PIC_FIRST + 8);
	outb(PIC1_DATA, PIC_ICW3_SLAVE_ON_IR2);
	outb(PIC2_DATA, PIC_ICW3_SLAVE_ID);
	outb(PIC1_DATA, PIC_ICW4_8086);
	outb(PIC2_DATA, PIC_ICW4_8086);
	outb(PIC1_DATA, 0xff);
	outb(PIC2_DATA, 0xff);
}

/*
 * Count APIC timer ticks and TSC cycles during CALIBRATE_MS of the 8254 (mode 0: its
 * output goes high when the count reaches 0). Returns false if the 8254 never finishes.
 */
static bool calibrate(void)
{
	u32 count = PIT_HZ / (1000u / CALIBRATE_MS);
	u8 p61 = inb(PORT_61);

	outb(PORT_61, (u8)((p61 & ~PORT_61_SPEAKER) | PORT_61_GATE2));
	outb(PIT_CMD, PIT_CH2_MODE0);
	wr(LAPIC_TIMER_DIV, TIMER_DIV_16);
	wr(LAPIC_LVT_TIMER, LVT_MASKED | LAPIC_VEC_TIMER);
	outb(PIT_CH2, (u8)count);
	outb(PIT_CH2, (u8)(count >> 8));
	wr(LAPIC_TIMER_INIT, 0xffffffffu);
	u64 tsc0 = rdtsc();
	u32 polls = 0;

	while (!(inb(PORT_61) & PORT_61_OUT2) && ++polls < PIT_MAX_POLLS)
		;
	u32 ticks = 0xffffffffu - rd(LAPIC_TIMER_CUR);
	u64 cycles = rdtsc() - tsc0;

	wr(LAPIC_TIMER_INIT, 0);
	outb(PORT_61, p61);
	if (polls >= PIT_MAX_POLLS || ticks == 0)
		return false;
	timer_hz = (u64)ticks * PIT_HZ / count;
	tsc_hz = cycles * PIT_HZ / count;
	return true;
}

bool lapic_init(void)
{
	u32 a, b, c, d;

	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
	if (!(d & CPUID_1_EDX_APIC))
		return false;

	u64 base = rdmsr(MSR_APIC_BASE);

	/* x2APIC mode disables the registers in memory; the way back is through "disabled"
	 * (Intel SDM Vol. 3A, 11.12.5). */
	if (base & APIC_BASE_X2APIC)
		wrmsr(MSR_APIC_BASE, base & ~(APIC_BASE_X2APIC | APIC_BASE_ENABLE));
	base = (base & ~APIC_BASE_X2APIC) | APIC_BASE_ENABLE;
	wrmsr(MSR_APIC_BASE, base);
	if (!x86_mmu_map_device(base & APIC_BASE_ADDRESS, LAPIC_MMIO_SIZE))
		return false;
	regs = (volatile u32 *)(uptr)(base & APIC_BASE_ADDRESS);

	pic_disable();
	wr(LAPIC_TPR, 0);		       /* accept every priority */
	wr(LAPIC_LVT_LINT0, LVT_MASKED);       /* the PIC's line: masked */
	wr(LAPIC_LVT_LINT1, LVT_DELIVERY_NMI); /* the NMI line, as wired on PCs */
	wr(LAPIC_LVT_ERROR, LVT_MASKED);
	wr(LAPIC_LVT_TIMER, LVT_MASKED | LAPIC_VEC_TIMER);
	wr(LAPIC_SVR, SVR_ENABLE | LAPIC_VEC_SPURIOUS);
	if (!calibrate())
		timer_hz = tsc_hz = 0;
	return true;
}

void lapic_eoi(void)
{
	wr(LAPIC_EOI, 0);
}

void lapic_send_self(u8 vector)
{
	wr(LAPIC_ICR_HIGH, 0);
	wr(LAPIC_ICR_LOW, ICR_DEST_SELF | vector);
	while (rd(LAPIC_ICR_LOW) & ICR_PENDING)
		;
}

void lapic_timer_start(u32 hz)
{
	if (!timer_hz || !hz)
		return;
	wr(LAPIC_TIMER_DIV, TIMER_DIV_16);
	wr(LAPIC_LVT_TIMER, LVT_MASKED | LVT_TIMER_PERIODIC | LAPIC_VEC_TIMER);
	wr(LAPIC_TIMER_INIT, (u32)(timer_hz / hz));
}

void lapic_timer_mask(bool masked)
{
	u32 lvt = rd(LAPIC_LVT_TIMER);

	wr(LAPIC_LVT_TIMER, masked ? lvt | LVT_MASKED : lvt & ~LVT_MASKED);
}

u64 lapic_timer_hz(void)
{
	return timer_hz;
}

u64 lapic_tsc_hz(void)
{
	return tsc_hz;
}

u32 lapic_id(void)
{
	return rd(LAPIC_ID) >> 24;
}

u32 lapic_version(void)
{
	return rd(LAPIC_VERSION);
}
