/*
 * Project: Wyrm OS
 * Date: 2026-11-30
 * Authors: kwan, oda, sokpheng001
 *
 * Start a user program stored as a file: a flat, position-independent binary in the
 * root directory of a FAT32 volume (see user/README.md).
 */

#ifndef WYRM_EXEC_H
#define WYRM_EXEC_H

#include "fs/fat32.h"
#include "pmm.h"
#include "types.h"
#include "user.h"

#ifndef __ASSEMBLY__

/* Largest program file: what user_spawn can map as code. */
#define EXEC_MAX_SIZE (USER_MAX_PAGES * PMM_PAGE_SIZE)

/*
 * Read the file name from fs and start it as a user program with arg in x0 and the
 * permissions in perms (user_spawn). name also becomes the program's thread name, so
 * it must stay valid while the program runs. Returns the program, or NULL if the file is
 * missing, is a directory, is empty or larger than EXEC_MAX_SIZE, cannot be read, or
 * the program cannot be started.
 */
struct user_proc *exec_file(struct fat32 *fs, const char *name, u64 arg, u32 perms);

#endif /* !__ASSEMBLY__ */

#endif /* WYRM_EXEC_H */
