<!--
  Project: Wyrm OS
  Date: 2026-12-18
  Authors: kwan, oda, sokpheng001
-->

# Wyrm OS — Developer guide

For anyone who wants to read, change or continue the Wyrm OS source code. It explains how
the code is organised, how the system starts, how the main parts fit together, and how to
add things. The rules every change must follow are in [CONTRIBUTING.md](../CONTRIBUTING.md);
read that too, before your first commit.

## 1. First hour

1. Read [README.md](../README.md), [docs/VISION.md](VISION.md) (what we are building and why)
   and [CONTRIBUTING.md](../CONTRIBUTING.md) (from-scratch rule, file headers, style).
2. Install the tools listed in the README (an AArch64 cross compiler, QEMU, `dtc`,
   `clang-format`; for the PC build also `clang`, `lld` and OVMF).
3. Build and boot:

   ```sh
   make run              # QEMU "virt" (64-bit ARM); quit with Ctrl-A then X
   make BOARD=pc run     # a UEFI PC (QEMU q35 + OVMF)
   make test             # every host test and QEMU boot run (about 10 minutes)
   ```

   At the `wyrm>` prompt, type `help`.
4. Look at [docs/ROADMAP.md](ROADMAP.md): the next piece of work is always the first
   unticked item. [CHANGELOG.md](../CHANGELOG.md) tells the story of each finished step,
   with the tests and deliberate breaks that proved it.

## 2. The big picture

```
  user programs (user/)          run in user mode, one address space each
  ─────────────── system calls (include/syscall.h), checked against permissions
  kernel (kernel/, fs/, lib/)    portable: never touches hardware directly
  ─────────────── two interfaces
  arch/<arch>/  (include/arch.h) CPU: exceptions, MMU, context switch, user mode
  board/<board>/ (include/hal.h) machine: console, interrupts, timer, devices
  drivers/<device>/              one folder per device, chosen per board
  ─────────────── hardware or QEMU
```

Two rules keep this portable:

- **kernel/ never touches hardware.** It calls the CPU through `arch_*` functions
  (`include/arch.h`) and the machine through `hal_*` functions (`include/hal.h`).
- **Everything outside the kernel is untrusted.** Values from disks, devices, firmware tables
  and programs are checked before use (see [docs/SECURITY.md](SECURITY.md)).

Architectures: `aarch64` and `x86_64`. Boards: `virt` (QEMU's ARM machine, also UEFI ARM
virtual machines such as UTM and Parallels), `rpi4` (Raspberry Pi 4) and `pc` (x86_64 UEFI
PCs and their virtual machines: VMware, VirtualBox, Hyper-V, QEMU/KVM).

## 3. Source tree

| Folder | What lives there |
|---|---|
| `arch/aarch64/` | ARM start-up (`boot.S`), exception vectors (`vectors.S`, `exception.c`), MMU (`mmu.c`), context switch (`context.S`), CPU features (`cpu.c`) |
| `arch/x86_64/` | PC kernel entry (`entry.S`, `start.c`: the PC's `kernel_main`), GDT/IDT, local and I/O APIC, MMU, system call entry (`syscall.c`), ACPI tables (`acpi.c`) |
| `board/virt/`, `board/rpi4/` | The ARM boards' HAL (`board.c`), memory layout (`linker.ld`, `board.h`) and driver list (`board.mk`) |
| `board/pc/` | The PC's HAL (`hal.c`) and its build file `pc.mk`, which lists the PC kernel's sources |
| `boot/uefi/` | The PC UEFI loader (`BOOTX64.EFI`) and the code shared with the ARM loader (`kload.c`: read and verify the signed kernel) |
| `boot/uefi-aarch64/` | The ARM UEFI loader (`BOOTAA64.EFI`) |
| `kernel/` | Portable kernel: start-up (`main.c`), memory (`mem.c`, `pmm.c`, `vm.c`, `heap.c`), threads (`thread.c`), interrupts and time, console and screen, block devices and GPT, program loading (`exec.c`), user mode and system calls (`user.c`), permissions, IPC, files, keys, random numbers, the shell, and the boot self-tests (`selftest*.c`) |
| `fs/` | FAT32, read and write, crash-safe write order |
| `lib/` | Freestanding library: strings, `kprintf`, Device Tree, ACPI and AML readers, the font, 2D drawing (`gfx.c`), CRC-32, and the cryptography (SHA-3, ML-KEM, ML-DSA, SLH-DSA, ChaCha20-Poly1305) |
| `drivers/` | Device drivers: serial (PL011, 16550), interrupt controllers (GICv2/v3), timer, PCI, storage (virtio-blk, AHCI, NVMe, SD), USB (xHCI, keyboards, mice, tablets, sticks), virtio input and console, framebuffers |
| `include/` | Headers, mirroring the folders above (`include/drivers/`, `include/lib/`, `include/fs/`, `include/arch/<arch>/`) |
| `user/` | Example user programs, in assembly for each architecture (`user/aarch64/`, `user/x86_64/`) |
| `tools/` | Host tools: the disk image maker (`mkdisk`), VHD maker (`mkvhd`), kernel signer (`slhsign`) |
| `tests/` | Host tests (`*_test.sh` with `*_test.c`), the QEMU boot runs (`boot_test.sh`), the test disk (`tests/disk/`) and test helpers (key sender, screen checker) |
| `docs/` | Vision, hardware, roadmap, security, research, desktop design, this guide, daily progress reports |

Every folder has a `README.md` with more detail on its files.

## 4. How Wyrm OS starts

**ARM, direct boot (`virt`, `rpi4`):** QEMU or the Pi firmware loads `kernel8.img` and jumps
to `arch/aarch64/boot.S` with the Device Tree's address in `x0`. `boot.S` drops to EL1, sets
up a stack, clears `.bss` and calls `kernel_main` (`kernel/main.c`).

**ARM, UEFI (`virt` with UEFI, UTM, Parallels, ARM laptops):** the firmware runs
`BOOTAA64.EFI` (`boot/uefi-aarch64/`), which reads `\WYRM\KERNEL.ELF`, checks its
SLH-DSA signature `\WYRM\KERNEL.SIG` against the public key built into the loader, loads it,
leaves the firmware and enters the same `kernel_main` with a `struct boot_info`
(`include/boot_info.h`: memory map, screen, ACPI tables, boot disk).

**PC:** the firmware runs `BOOTX64.EFI` (`boot/uefi/loader.c`), which does the same for the
x86_64 kernel and jumps to `arch/x86_64/entry.S`, which calls `x86_start` in
`arch/x86_64/start.c`.

**Then, in order** (`kernel_main`; `x86_start` follows the same plan): exception vectors,
`hal_init` and the console, the boot report (`Wyrm OS 0.7.0-dev`, board, memory), physical
memory (`mem_init`, `pmm`), the kernel's page tables (`vm_init`), the random generator,
the heap, threads, ACPI, the screen, devices (`hal_devices_init`: Device Tree, PCI and
ACPI devices, each driver registering what it finds), the keyboard and pointer, the boot
disk (GPT, then FAT32), the timer and interrupts, the self-tests of a test build, then the
first program `HELLO.BIN` and the shell.

## 5. The main parts

**Memory.** `pmm.c` hands out physical pages from the memory map (a bitmap). `vm.c` builds
the kernel's page tables through `arch_mmu_*`: code read-only and executable, data
non-executable, devices uncached (on the PC, an unmapped guard page under the boot stack;
thread stacks carry an end marker checked at every switch). `heap.c` gives
`kmalloc`/`kfree` on top, with checks that catch overflows into freed blocks.

**Threads.** `thread.c` is a preemptive round-robin scheduler: each thread runs for
`THREAD_SLICE_TICKS` timer ticks; `thread_yield`, `thread_block` and `thread_wake` are the
building blocks of everything that waits. The switch itself is `arch_context_switch`.

**Interrupts and time.** The board's interrupt controller sits behind `hal_irq_*`; drivers
register handlers with `irq.c`. `time.c` counts ticks from `hal_timer_*` and reads the
free-running counter for `time_uptime_ms`.

**Console and screen.** `kprintf` (`lib/kprintf.c`) writes through `console.c` to the serial
port and, once there is a screen, to the text console `fbcon.c`, drawn with our own font
(`lib/font.c`). Text from programs or files goes through `console_write_untrusted`, which
replaces control bytes so nobody can fake kernel output. The console draws into a back
buffer in memory (`backbuf.c`) and only the changed rectangles are copied to the screen; the
mouse pointer's arrow (`lib/cursor.c`) floats above it as an overlay, added during that copy
and never drawn into the buffer. `lib/gfx.c` is the clipped 2D drawing library the desktop is
built on, with text in any colour and size from `lib/gfx_text.c`; `wm.c` is the window manager
(windows, stacking order, title bars) drawing with it.

**Devices.** A driver finds its device (from the Device Tree, PCI or ACPI), checks every
value the device or firmware gives it, and registers with a kernel layer: `block.c` for
disks and partitions, `keyboard.c` for key presses, `pointer.c` for mice and tablets, `fb.c`
for screens. The kernel uses those layers, never a driver directly.

**Files.** `gpt.c` finds partitions; `fs/fat32.c` reads and writes FAT32, writing in an order
that leaves the disk valid if the power fails at any point. `file.c` gives programs open,
read, close and list on the boot volume.

**Programs and system calls.** `exec.c` loads a flat program from the disk into a fresh
address space. Programs call the kernel with `svc` (ARM, number in `x8`) or `syscall` (PC,
number in `rax`); both arrive in `user_syscall` (`kernel/user.c`). Every call that touches a
resource checks the caller's **permissions** (`include/perm.h`: console, files, network,
camera, microphone) at that moment. A program can give permissions up, never gain them.
Data crosses between program and kernel only through the checked copy helpers in
`kernel/user.c`, which make sure the program's memory really is its own first.

**Security pieces.** `random.c` (a SHAKE256 generator, seeded from the CPU and firmware),
`keys.c` (keys stay in the kernel; programs hold handles and seal data with
ChaCha20-Poly1305), signed kernels (SLH-DSA, checked by the loaders), and stack canaries
and heap checks (`hardening.c`, `heap.c`). The post-quantum choices are explained in
[docs/SECURITY.md](SECURITY.md).

## 6. Building

- `make` builds `BOARD=virt` (default), `make BOARD=rpi4`, `make BOARD=pc`. Output goes to
  `build/<board>/`, never into the source tree.
- The ARM boards build every `.c`/`.S` in `arch/<arch>/`, `board/<board>/`, `kernel/`, `lib/`,
  `fs/` and the drivers named in `board/<board>/board.mk`. The PC lists its kernel sources in
  `board/pc/pc.mk` (`KERNEL_SRCS`): **add new kernel files there too**.
- `make BOARD=pc image` and `make image` build the bootable disk images
  (`wyrm-pc.img`, `.vmdk`, `.vhd`; `wyrm-arm64.img`).
- `make KERNEL_TEST=<name>` builds a self-test kernel (into `build/<board>-test-<name>/`),
  for example `KERNEL_TEST=user`.
- `make format` and `make check-format` run clang-format; `V=1` shows full commands.
- Compiler warnings are errors (`-Wall -Wextra -Werror`).

## 7. Testing

Three kinds of tests, all run by `make test` and by CI on every push:

1. **Host tests** (`tests/*_test.sh` + `*_test.c`): kernel code compiled for your computer
   and tested directly: the library, cryptography (against official test vectors), FAT32
   (with writes cut off at every point), GPT, the font and console, 2D drawing, USB report
   parsing and more. Fast; run one with `sh tests/gfx_test.sh`.
2. **Boot runs** (`tests/boot_test.sh`): each run boots a kernel in QEMU, types on its
   keyboard if needed, and checks the serial output (and sometimes a screen dump) for
   expected lines. Run a few with `RUNS="virt-shell pc-shell" sh tests/boot_test.sh`; logs
   are in `build/test/`.
3. **Self-test kernels** (`kernel/selftest*.c`, `KERNEL_TEST=...`): kernels that test
   themselves from the inside (memory, threads, user mode, faults that must be caught) and
   print the result for a boot run to check.

**Deliberate breaks.** For every protection or check you add, break it on purpose once
(skip the check, change a bound by one) and confirm a test fails, then restore it. The
CHANGELOG lists the breaks each step was proved with. Never make a test pass by weakening it.

## 8. Recipes

**Add a shell command.** In `kernel/shell.c`: a line in `cmd_help`, a branch in
`run_command`. Then add its input and expected output to the `shell` run in
`tests/boot_test.sh` (`SHELL_INPUT` and the `shell)` case).

**Add a system call.** Give it a number and a comment describing its contract in
`include/syscall.h`; handle it in `user_syscall` (`kernel/user.c`), checking the permission
it needs and every argument (never dereference a program's pointer: use the checked copy
helpers in `kernel/user.c`). Test it from a user program in `arch/*/user_selftest.S` for **both**
architectures, including the refusals (bad pointer, missing permission).

**Add a driver.** Create `drivers/<name>/<name>.c` and `include/drivers/<name>.h`, written
from the device's specification (cite it in the header comment). Add `<name>` to the
`DRIVERS` of each ARM board that has the device, and its file to `KERNEL_SRCS` in
`board/pc/pc.mk` if the PC has it. Probe from the board's `hal_devices_init` path (Device
Tree, PCI or ACPI) and register with the matching kernel layer. Add a boot run with the
device attached in QEMU.

**Add a host test.** Write `tests/<name>_test.c` and `tests/<name>_test.sh` (copy the shape of
`tests/gfx_test.sh`). `make test` picks up every `tests/*.sh` automatically.

**Add kernel code that uses the CPU or the machine.** Add an `arch_*` or `hal_*` function to
`include/arch.h` or `include/hal.h` and implement it for every architecture or board, rather
than calling hardware from `kernel/`.

## 9. Debugging

- The serial console is your friend: every boot prints a report, and `kprintf` works from
  very early on.
- `make debug` (or `make BOARD=pc debug`) starts QEMU paused with a GDB server on port 1234:
  `gdb build/virt/wyrm.elf -ex 'target remote :1234'`.
- A failing boot run prints the console output; full logs are in `build/test/boot-<run>.log`.
- Faults in the kernel print the exception, the address and the registers, then halt.

## 10. Workflow

- Work on the `dev` branch. `main` only receives finished, tested roadmap phases, each
  tagged `vX.Y.Z`.
- One roadmap step per commit: code, tests, a ticked roadmap item and a CHANGELOG entry under
  `## [Unreleased]`, together. If a step is too big, split it in the roadmap first.
- Every new file starts with the author header (CONTRIBUTING.md §2); its `Date` never changes.
- Before committing: `make check-format`, all three boards build without warnings, `make test`
  passes. After pushing, check that CI passes.
- Changes to the desktop's look are shown as a mock-up first and recorded in
  [docs/DESIGN.md](DESIGN.md).
