/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Names a hypervisor from its CPUID signature (lib/hypervisor.c), so boot reports from
 * testers say which virtual machine they ran in.
 */

#ifndef OS001_LIB_HYPERVISOR_H
#define OS001_LIB_HYPERVISOR_H

#include "types.h"

/* The signature: EBX, ECX and EDX of CPUID leaf 0x40000000, 4 bytes each, in that order. */
#define HYPERVISOR_SIG_LEN 12

/*
 * The hypervisor's name ("Hyper-V", "KVM", ...), or NULL for a signature not known here.
 * The signature comes from the hypervisor and is untrusted: out receives a printable copy
 * of it (each byte outside ASCII 0x20-0x7e becomes '?', trailing NULs and spaces dropped),
 * always NUL-terminated.
 */
const char *hypervisor_name(const u8 sig[HYPERVISOR_SIG_LEN], char out[HYPERVISOR_SIG_LEN + 1]);

#endif /* OS001_LIB_HYPERVISOR_H */
