/*
 * Project: OS-001
 * Date: 2026-12-11
 * Authors: kwan, oda, sokpheng001
 *
 * The ACPI tables on 64-bit ARM machines with UEFI firmware (kernel/acpi.c), found
 * through the root pointer OS-001's UEFI loader hands over.
 */

#ifndef OS001_ACPI_H
#define OS001_ACPI_H

#include "types.h"

#ifndef __ASSEMBLY__

/*
 * Check the ACPI tables the loader named (mem_boot_info) and report them: revision,
 * firmware maker and the table signatures. Only tables inside RAM are read. Returns
 * false if there are none or they are not valid.
 */
bool acpi_tables_init(void);

#endif /* !__ASSEMBLY__ */

#endif /* OS001_ACPI_H */
