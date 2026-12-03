<!--
  Project: OS-001
  Date: 2026-11-30
  Authors: kwan, oda, sokpheng001
-->

# `user/`

User programs that live on disk, not inside the kernel. Each `user/<arch>/<name>.S` is
assembled into a flat binary `build/<board>/user/<NAME>.BIN` (upper case, an 8.3 name) and
stored on the test disk next to the files in `tests/disk/`. The kernel loads a program with
`exec_file` (`include/exec.h`) into a new address space at `USER_BASE`.

A program must be position-independent, at most `USER_MAX_PAGES` pages, start at its first
byte with its argument in the first argument register, and reach the kernel only through the
system call instruction (numbers in `include/syscall.h`):

- `aarch64/`: `adr` for addresses, argument in `x0`, `svc #0` with the number in `x8`.
- `x86_64/`: RIP-relative addresses, argument in `rdi`, `syscall` with the number in `rax`
  (arguments in `rdi`, `rsi`, `rdx`, `r10`, `r8`, `r9`; `rcx` and `r11` are lost). Linked by
  `ld.lld` straight into a flat binary.

Programs:

- `hello.S` (`HELLO.BIN`, both architectures): prints a greeting and exits with its argument
  plus one.
