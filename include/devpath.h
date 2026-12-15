/*
 * Project: OS-001
 * Date: 2026-12-08
 * Authors: kwan, oda, sokpheng001
 *
 * UEFI device paths (boot/uefi/devpath.c): finding the GPT partition the loader was read
 * from. Free of firmware calls, so it is tested on the host (tests/devpath_test.c).
 */

#ifndef OS001_ARCH_X86_64_DEVPATH_H
#define OS001_ARCH_X86_64_DEVPATH_H

#include "types.h"

#ifndef __ASSEMBLY__

/* Longest device path walked: no real path comes near it. */
#define DEVPATH_MAX_BYTES 4096u

/*
 * Walk the device path at path, at most max bytes of it (and DEVPATH_MAX_BYTES), node by
 * node until its end node (UEFI 2.10, 10.2 and 10.3.5.1). If it holds a hard drive node
 * of a GPT partition (partition format GPT, signature type GUID), copy that partition's
 * unique GUID to guid and return true. Returns false for any other path, or one whose
 * nodes are malformed (a length under 4, or past the end).
 */
bool devpath_gpt_partition(const u8 *path, u32 max, u8 guid[16]);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ARCH_X86_64_DEVPATH_H */
