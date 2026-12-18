/*
 * Project: Wyrm OS
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Hypervisor names by CPUID signature. Hypervisors put a 12-byte vendor signature in
 * CPUID leaf 0x40000000 (EBX, ECX, EDX), a range Intel and AMD leave to them, and set
 * leaf 1 ECX bit 31. The signatures are those each vendor publishes (Microsoft's Hyper-V
 * Top Level Functional Specification, its hypervisor CPUID leaves; VMware's and the KVM,
 * Xen, bhyve and QEMU documentation).
 */

#include "lib/hypervisor.h"

static const struct {
	char sig[HYPERVISOR_SIG_LEN + 1]; /* room for the literal's NUL, not compared */
	const char *name;
} known[] = {
    {"Microsoft Hv", "Hyper-V"},
    {"KVMKVMKVM\0\0\0", "KVM"},
    {"VMwareVMware", "VMware"},
    {"VBoxVBoxVBox", "VirtualBox"},
    {"TCGTCGTCGTCG", "QEMU (TCG emulation)"},
    {"XenVMMXenVMM", "Xen"},
    {"bhyve bhyve ", "bhyve"},
    {" lrpepyh  vr", "Parallels"},
};

#define PRINT_FIRST 0x20
#define PRINT_LAST  0x7e

const char *hypervisor_name(const u8 sig[HYPERVISOR_SIG_LEN], char out[HYPERVISOR_SIG_LEN + 1])
{
	usize len = HYPERVISOR_SIG_LEN;

	for (usize i = 0; i < HYPERVISOR_SIG_LEN; i++)
		out[i] = sig[i] >= PRINT_FIRST && sig[i] <= PRINT_LAST ? (char)sig[i] : '?';
	while (len > 0 && (sig[len - 1] == 0 || sig[len - 1] == ' '))
		len--;
	out[len] = '\0';

	for (usize k = 0; k < sizeof(known) / sizeof(known[0]); k++) {
		usize i = 0;

		while (i < HYPERVISOR_SIG_LEN && (u8)known[k].sig[i] == sig[i])
			i++;
		if (i == HYPERVISOR_SIG_LEN)
			return known[k].name;
	}
	return NULL;
}
