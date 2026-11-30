<!--
  Project: OS-001
  Date: 2026-11-30
  Authors: kwan, oda, sokpheng001
-->

# `user/`

User programs that live on disk, not inside the kernel. Each `user/<name>.S` is assembled into
a flat binary `build/<board>/user/<NAME>.BIN` (upper case, an 8.3 name) and stored on the test
disk next to the files in `tests/disk/`. The kernel loads a program with `exec_file`
(`include/exec.h`) into a new address space at `USER_BASE`.

A program must be position-independent (`adr`, no absolute addresses), at most
`USER_MAX_PAGES` pages, start at its first byte with its argument in `x0`, and reach the kernel
only through `svc` (system call numbers in `include/syscall.h`).

- `hello.S` (`HELLO.BIN`): prints a greeting and exits with its argument plus one.
