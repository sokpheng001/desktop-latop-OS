/*
 * Project: OS-001
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Finds the \_S5 sleep type values in ACPI Machine Language, written from the ACPI
 * Specification 6.5, section 20 (AML grammar: 20.2.5.1 NameOp, 20.2.5.4 PackageOp and
 * PkgLength, 20.2.3 data objects) and 7.4.2 (the \_Sx objects). There is no AML
 * interpreter: the firmware's definition Name (_S5_, Package () {...}) is found by its
 * bytes, which is how every firmware writes it in practice; a \_S5 computed by a method
 * is not supported.
 */

#include "lib/aml.h"

#define AML_NAME_OP	 0x08u
#define AML_ROOT_CHAR	 0x5cu /* '\' */
#define AML_PACKAGE_OP	 0x12u
#define AML_ZERO_OP	 0x00u
#define AML_ONE_OP	 0x01u
#define AML_BYTE_PREFIX	 0x0au
#define AML_WORD_PREFIX	 0x0bu
#define AML_DWORD_PREFIX 0x0cu
#define SLP_TYP_MAX	 7u /* SLP_TYPx is a 3-bit field (4.8.3.2.1) */

/* One integer data object at aml[*at] (ZeroOp, OneOp or a byte, word or dword
 * constant); false if there is none or it runs past len. */
static bool read_int(const u8 *aml, u32 len, u32 *at, u32 *v)
{
	u32 p = *at, n;

	if (p >= len)
		return false;
	switch (aml[p]) {
	case AML_ZERO_OP:
		*v = 0;
		*at = p + 1;
		return true;
	case AML_ONE_OP:
		*v = 1;
		*at = p + 1;
		return true;
	case AML_BYTE_PREFIX:
		n = 1;
		break;
	case AML_WORD_PREFIX:
		n = 2;
		break;
	case AML_DWORD_PREFIX:
		n = 4;
		break;
	default:
		return false;
	}
	if (n > len - p - 1)
		return false;
	*v = 0;
	for (u32 i = 0; i < n; i++)
		*v |= (u32)aml[p + 1 + i] << (8 * i);
	*at = p + 1 + n;
	return true;
}

/* The package after the name at aml[at]: its first one or two integers. */
static bool read_package(const u8 *aml, u32 len, u32 at, u8 *typ_a, u8 *typ_b)
{
	if (at >= len || aml[at] != AML_PACKAGE_OP)
		return false;
	at++;
	if (at >= len)
		return false;
	/* PkgLength: bits 7-6 of the lead byte count the bytes that follow it (20.2.4). */
	at += 1 + (aml[at] >> 6u); /* at most 4 bytes on: the check below covers it */
	if (at >= len || aml[at] == 0)
		return false; /* NumElements: an empty package has no values */
	u32 count = aml[at++], a, b;

	if (!read_int(aml, len, &at, &a) || a > SLP_TYP_MAX)
		return false;
	b = a;
	if (count >= 2 && (!read_int(aml, len, &at, &b) || b > SLP_TYP_MAX))
		return false;
	*typ_a = (u8)a;
	*typ_b = (u8)b;
	return true;
}

bool aml_find_s5(const u8 *aml, u32 len, u8 *typ_a, u8 *typ_b)
{
	for (u32 i = 1; len >= 4 && i <= len - 4; i++) {
		if (aml[i] != '_' || aml[i + 1] != 'S' || aml[i + 2] != '5' || aml[i + 3] != '_')
			continue;
		/* Name (_S5_ ...) or Name (\_S5_ ...): the name must follow a NameOp. */
		bool named = aml[i - 1] == AML_NAME_OP ||
			     (i >= 2 && aml[i - 1] == AML_ROOT_CHAR && aml[i - 2] == AML_NAME_OP);

		if (named && read_package(aml, len, i + 4, typ_a, typ_b))
			return true;
	}
	return false;
}
