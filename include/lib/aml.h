/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * The one thing the kernel reads from ACPI Machine Language (lib/aml.c): the sleep type
 * values of the \_S5 (soft off) object, which switching the machine off needs.
 */

#ifndef OS001_LIB_AML_H
#define OS001_LIB_AML_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Look in the AML byte code aml (len bytes: a DSDT or SSDT body, after its header) for
 * the definition Name (_S5_, Package () {a, b, ...}) and return its first two values in
 * *typ_a and *typ_b (both a if the package has only one). The AML comes from firmware and
 * is not trusted: nothing past len is read, and values that do not fit the 3-bit
 * SLP_TYP field are refused. Returns false if there is no usable \_S5.
 */
bool aml_find_s5(const u8 *aml, u32 len, u8 *typ_a, u8 *typ_b);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_LIB_AML_H */
