/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * I/O APIC (Intel 82093AA I/O APIC datasheet): an index register and a data window in
 * memory, and one 64-bit redirection entry per input that names the vector, the
 * polarity, the trigger mode, the mask and the destination CPU. Every input starts
 * masked; an input is unmasked only when the kernel routes it.
 */

#include "arch/x86_64/ioapic.h"
#include "arch/x86_64/mem.h"

#define IOREGSEL	 0x00
#define IOWIN		 0x10
#define IOAPIC_MMIO	 0x20
#define IOAPICVER	 0x01
#define IOREDTBL(n)	 (0x10u + 2u * (n))
#define VER_MAX_REDIR(v) (((v) >> 16) & 0xffu)

/* Redirection entry, low half: vector 7:0, fixed delivery, physical destination. */
#define REDIR_ACTIVE_LOW (1u << 13)
#define REDIR_LEVEL	 (1u << 15)
#define REDIR_MASKED	 (1u << 16)
#define REDIR_DEST_SHIFT 24 /* in the high half */

struct ioapic {
	volatile u32 *regs;
	u32 gsi_base;
	u32 inputs;
};

static struct ioapic ioapics[ACPI_MAX_IOAPICS];
static int count;

static u32 rd(const struct ioapic *io, u32 reg)
{
	io->regs[IOREGSEL / 4] = reg;
	return io->regs[IOWIN / 4];
}

static void wr(const struct ioapic *io, u32 reg, u32 v)
{
	io->regs[IOREGSEL / 4] = reg;
	io->regs[IOWIN / 4] = v;
}

static struct ioapic *serving(u32 gsi)
{
	for (int i = 0; i < count; i++)
		if (gsi >= ioapics[i].gsi_base && gsi - ioapics[i].gsi_base < ioapics[i].inputs)
			return &ioapics[i];
	return NULL;
}

u32 ioapic_init(const struct acpi_info *info)
{
	u32 top = 0;

	count = 0;
	for (int i = 0; i < info->nioapics; i++) {
		const struct acpi_ioapic *a = &info->ioapics[i];

		if (!x86_mmu_map_device(a->address, IOAPIC_MMIO))
			continue;
		struct ioapic *io = &ioapics[count++];

		io->regs = (volatile u32 *)(uptr)a->address;
		io->gsi_base = a->gsi_base;
		io->inputs = VER_MAX_REDIR(rd(io, IOAPICVER)) + 1;
		for (u32 n = 0; n < io->inputs; n++) {
			wr(io, IOREDTBL(n), REDIR_MASKED);
			wr(io, IOREDTBL(n) + 1, 0);
		}
		if (io->gsi_base + io->inputs > top)
			top = io->gsi_base + io->inputs;
	}
	return top;
}

bool ioapic_route(u32 gsi, u8 vector, u32 flags, u8 dest)
{
	struct ioapic *io = serving(gsi);

	if (!io)
		return false;
	u32 n = gsi - io->gsi_base;
	u32 low = vector | (flags & ACPI_IRQ_ACTIVE_LOW ? REDIR_ACTIVE_LOW : 0) |
		  (flags & ACPI_IRQ_LEVEL ? REDIR_LEVEL : 0);

	/* Destination first, while the entry is still masked; unmask last. */
	wr(io, IOREDTBL(n), low | REDIR_MASKED);
	wr(io, IOREDTBL(n) + 1, (u32)dest << REDIR_DEST_SHIFT);
	wr(io, IOREDTBL(n), low);
	return true;
}

bool ioapic_mask(u32 gsi)
{
	struct ioapic *io = serving(gsi);

	if (!io)
		return false;
	u32 n = gsi - io->gsi_base;

	wr(io, IOREDTBL(n), rd(io, IOREDTBL(n)) | REDIR_MASKED);
	return true;
}
