/*
 * Project: OS-001
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel signatures: what the build signs and the loader checks (SLH-DSA-SHAKE-256s,
 * FIPS 205, pure variant). Shared by tools/slhsign.c and the UEFI loader.
 */

#ifndef OS001_KERNEL_SIG_H
#define OS001_KERNEL_SIG_H

#include "lib/slhdsa.h"

/* Domain separation: a kernel signature can never pass as a signature of anything else. */
#define KERNEL_SIG_CONTEXT "OS-001 kernel"

#ifndef __ASSEMBLY__
/* The public key the loader trusts, made by `slhsign pubkey-c` from the build's key. */
extern const u8 kernel_sig_pubkey[SLHDSA_PK_BYTES];
#endif

#endif /* OS001_KERNEL_SIG_H */
