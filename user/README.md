<!--
  Project: Wyrm OS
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

Programs can keep data secret with the kernel's key store (`SYS_KEY_NEW`, `SYS_KEY_SEAL`,
`SYS_KEY_OPEN`, `SYS_KEY_DESTROY`): the key stays in the kernel and the program holds a handle.
Sealing works in place in a buffer on the program's stack: the data starts 12 bytes in (after
room for the nonce), and the sealed message is 28 bytes longer (nonce and tag). At most 1024
bytes per call and 8 keys per program; a program's keys are wiped when it ends.

Programs started with the files permission can read files on the boot volume: `SYS_OPEN`
(name and length, an 8.3 name such as `hello.txt`) returns a descriptor, `SYS_READ` fills a
buffer on the program's stack, `SYS_CLOSE` frees the descriptor. At most 8 files are open at
once. Every open and read needs the permission at that moment, so a program that drops it
can no longer read even the files it has open.
`SYS_LIST` (an index from 0) gives the names in the root directory one at a time, a
directory's name ending in `/`, and 0 after the last.

Programs:

- `hello.S` (`HELLO.BIN`, both architectures): prints a greeting and exits with its argument
  plus one.
