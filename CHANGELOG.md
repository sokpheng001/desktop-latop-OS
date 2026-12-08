<!--
  Project: OS-001
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# Changelog

All notable changes to OS-001 are recorded in this file.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and the project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Changed
- The block layer holds up to 8 devices (disks and their partitions), and the `pc` kernel keeps one list of disks from every driver
- Roadmap: a new Phase 8 (v0.8.0) makes the `pc` image boot on most x86_64 PCs and PC virtual machines (NVMe, USB keyboards, mice and sticks, virtio, ACPI power off, VirtualBox and Hyper-V, a tested hardware list); ARM PCs and Apple Silicon virtual machines become Phase 9, and SMP and later work Phase 10. ML-DSA-87 is split into key generation, signing and verification, and the remaining post-quantum items follow Phase 8
- Version string set to `0.7.0-dev` for Phase 7 work
- The stack canary's source is reported on the `Random:` line instead of a `Harden:` line of its own, so the PC's boot report still fits on one screen

### Added
- `pc` board (x86_64 PCs with UEFI, `make BOARD=pc`, rules in `board/pc/pc.mk`), built with clang and lld-link
- OS-001 UEFI loader (`boot/uefi/`, from the UEFI 2.10 specification): a PE32+ application installed as `\EFI\BOOT\BOOTX64.EFI` in an EFI system partition folder. It programs COM1 directly through x86 port I/O, reports itself, the UEFI version, the firmware vendor and the free memory from the memory map, shows its name on the firmware's screen console, and stops the firmware's watchdog. `make BOARD=pc run` boots it in QEMU `q35` with OVMF
- The loader reads `\OS001\KERNEL.ELF` from its own disk (Loaded Image and Simple File System protocols), checks the ELF headers, takes the pages at the kernel's physical addresses from the firmware and copies its segments there, records the screen from the Graphics Output Protocol, leaves the firmware (`ExitBootServices`, retried once if the memory map changed) and jumps to the kernel with a `struct boot_info` (`include/arch/x86_64/boot_info.h`): the memory map in five simple region types, the kernel's range and the framebuffer
- First x86_64 kernel (`arch/x86_64/`): entered in long mode at 2 MiB on its own stack, it checks the boot information and reports the kernel range, usable RAM, the other memory by type and the screen on COM1 through `kprintf`. Built with clang for x86_64 ELF and linked with `ld.lld`
- 16550 UART driver (`drivers/uart16550/`, from the PC16550D datasheet), shared by the loader and the kernel; x86 port I/O helpers (`include/arch/x86_64/io.h`)
- `pc` boot run: OVMF must start the loader, the loader must load and start the kernel, and the kernel must report 900-1024 MiB of usable RAM out of QEMU's 1 GiB and a screen from UEFI
- CI installs clang, lld, QEMU for x86 and OVMF, and builds `BOARD=pc`
- x86_64 CPU setup (`arch/x86_64/gdt.c`, `idt.c`, `vectors.S`, from the Intel SDM Vol. 3A): the kernel loads its own GDT (kernel and user segments) and TSS, with separate interrupt stacks for double faults, NMIs and machine checks, and its own IDT. Every CPU exception is reported like on AArch64: name and vector, error code (decoded for page faults and selector errors), RIP, RSP, segments, control registers and all general registers, then the system halts
- `pc` self-test kernels (`make BOARD=pc KERNEL_TEST=fault|stack|pmm|rodata|nx|null|guard|irq|timer|ioapic|keyboard`) and boot runs: `pc-fault` must report an invalid opcode with the kernel's own selectors, `pc-stack` must turn an exception on a broken stack pointer into a double fault reported from its own stack
- x86_64 physical memory (`arch/x86_64/mem.c`): the usable regions of the UEFI memory map, above the first MiB, start the portable page allocator (`kernel/pmm.c`); when there are more regions than the allocator tracks, the neighbours with the smallest gap are joined and the gap is reserved. The firmware's page tables are walked from CR3 (4 or 5 levels) and every table page and every page they map read-only is kept from the allocator until the kernel has its own page tables. (OVMF maps its page tables read-only, so in QEMU that rule covers them too; the table rule is for firmware that leaves them writable.)
- The page allocator self-test moved to `kernel/selftest_pmm.c`, shared by all architectures; `pc-pmm` boot run (every free page taken, written and returned), and the `pc` run requires 900 MiB or more of free pages
- x86_64 page tables (`arch/x86_64/mmu.c`, from the Intel SDM Vol. 3A, chapter 4): the kernel replaces the firmware's mapping with its own 4- or 5-level tables. Kernel code is read-only and executable, constants read-only, data and stack writable but never executable; RAM and loader data are writable and not executable, ACPI tables read-only, the framebuffer writable; page 0, the page below the boot stack, firmware runtime areas and device memory are not mapped. 2 MiB pages are used where a whole block has the same permissions. No-execute, kernel write protection, SMEP, SMAP and UMIP are turned on when the CPU has them, and the boot report reads the registers back to show what is really on. The firmware's page tables and code pages are then returned to the page allocator
- `pc` self-test kernels and boot runs `pc-rodata`, `pc-nx`, `pc-null` (the AArch64 checks against the x86_64 tables, with the fault address from CR2) and `pc-guard` (a push into the stack's guard page ends in a double fault reported from its own stack); `pc` runs on QEMU's `-cpu max` and must report NX, SMEP, SMAP and UMIP on, `pc-basecpu` checks the report on a CPU without them. Double fault reports also show CR2
- x86_64 interrupts (`arch/x86_64/lapic.c`, `board/pc/hal.c`, from the Intel SDM Vol. 3A, chapter 11): the legacy 8259A PICs are moved off the exception vectors and masked, the local APIC is enabled (switched back from x2APIC mode if the firmware left it there) and mapped uncached, and its timer and the time-stamp counter are measured against channel 2 of the 8254. The PC implements the HAL's interrupt and timer functions with vectors as interrupt numbers: the IDT now covers all 256 vectors, end of interrupt goes to the local APIC, disabled vectors are dropped, and the counter is the time-stamp counter. The portable interrupt dispatch, tick, thread and heap code (`kernel/irq.c`, `time.c`, `thread.c`, `heap.c`) is now built for x86_64 too, with the thread switch and interrupt masking in `arch/x86_64/context.S` and `arch.c`. The kernel runs a 100 Hz tick
- `pc-irq` and `pc-timer` boot runs: a self-IPI must be dispatched and return, an interrupt with no handler must be reported once and then stay silent, and 50 ticks must take 500 ms within 10 % by the time-stamp counter
- ACPI on x86_64 (`arch/x86_64/acpi.c`, from the ACPI 6.5 specification): the loader passes the ACPI root pointer from the UEFI configuration table (`boot_info.acpi_rsdp`), and the kernel reads the root pointer, the XSDT (or RSDT) and the MADT: processors, I/O APICs, ISA interrupt overrides and whether 8259 PICs exist. Firmware tables are untrusted: each is mapped read-only and not executable where it is not mapped yet, and its signature, length (at most 1 MiB) and checksum are checked before use; MADT entries must lie inside the table
- I/O APIC driver (`arch/x86_64/ioapic.c`, from the 82093AA datasheet): every input is masked at start; the PC HAL routes global system interrupt g to vector 0x30 + g only when a driver enables it, with the polarity and trigger mode from the MADT (ISA defaults otherwise), and masks it again when disabled. The HAL counts interrupts dropped on disabled vectors
- `pc-ioapic` boot run: the 8254's ISA IRQ 0 must reach its handler through the I/O APIC on the GSI from the MADT override (2 in QEMU) and stop completely once masked; every `pc` run checks the ACPI and I/O APIC report
- Screen console on x86_64 PCs: the framebuffer UEFI set up (XRGB pixels) is registered with the portable framebuffer layer and the Phase 6 text console (`kernel/console.c`, `fb.c`, `fbcon.c`, `lib/font.c`, now built for x86_64 too), which replays the boot messages written before it and from then on shows everything the kernel prints; the PC HAL's console is COM1. A screen in the rarer XBGR layout is left alone (serial only) for now. The `pc` boot run compares the first lines on screen pixel for pixel with the host's rendering, as on the ARM boards
- PS/2 keyboard driver (`drivers/i8042/`, from IBM's PC/AT Technical Reference): the i8042 controller is tested and set to translate scancodes to set 1, whose codes for the main keys are the keyboard layer's key numbers; releases, the 0xe0 prefix (right Ctrl) and mouse bytes are handled. Every wait on the controller is bounded, so a PC without one boots with the keyboard off instead of hanging. It runs on ISA IRQ 1 through the I/O APIC; the PC kernel now also builds the keyboard layer (`kernel/keyboard.c`)
- The keyboard self-test moved to `kernel/selftest_keyboard.c`, shared by the boards; `pc-keyboard` boot run (a line with Shift, symbols and capitals typed through QEMU must come back exactly)
- PCI on x86_64 PCs (`drivers/pci/`, from the PCI Express Base Specification 4.0 and the PCI Firmware Specification 3.2): the kernel reads the MCFG table for the PCI Express configuration space, maps one bus's configuration space at a time (uncached, not executable) only when it scans it, and follows PCI-to-PCI bridges to the buses behind them. Each bus is scanned at most once, and a bridge may only lead to a later bus inside the firmware's range. The boot report lists every device with its class; in QEMU the SATA (AHCI) controller is at 00:1f.2. `pc-pci` boot run: a device behind a PCI Express root port must be found on the bridge's bus
- AHCI (SATA) driver (`drivers/ahci/`, from the Serial ATA AHCI 1.3.1 specification and ATA/ATAPI Command Set ACS-3), read-only: the PC kernel takes every AHCI controller found on PCI (memory decoding and bus mastering for it alone, its interrupt line off, BIOS handoff where supported) and sets up each port with a SATA disk. IDENTIFY DEVICE must report LBA48 and 512-byte sectors; reads use READ DMA EXT, polled, one command at a time. The device is only ever given two pages of the driver's own per port (command structures and a bounce page that data is copied out of); its answers are checked, including the byte count it reports; every wait has a time limit, and a port whose command fails is not used again. Disks are registered with the block layer and the kernel mounts the FAT32 volume on them (`fs/fat32.c` and `kernel/block.c` now build for x86_64)
- The PC build makes the FAT32 test disk too, attached in QEMU as the second SATA disk; `make BOARD=pc KERNEL_TEST=disk` and the `pc-disk` boot run: reads across the bounce page must match sector-by-sector reads, out-of-range, overflowing and wrapping requests and every write must be refused by the block layer and the driver, and both test files must come back whole through FAT32. Every `pc` run checks that the test disk image is unchanged afterwards
- User mode on x86_64 (`arch/x86_64/syscall.c`, `mmu.c`, `vectors.S`, `context.S`, from the Intel SDM Vols. 2B and 3A): programs run in ring 3, each in its own address space (one 1 GiB region at 256 GiB, with the kernel's own tables copied along its path, and kernel mappings frozen while any program exists). Programs reach the kernel with `SYSCALL` (number in RAX, arguments in RDI, RSI, RDX, R10, R8, R9); the kernel always returns with `IRETQ`, never `SYSRET`, so a non-canonical return address cannot fault in ring 0. `SYSCALL` clears interrupts, trap, direction, nested-task, IOPL and alignment-check flags, so a program cannot switch SMAP off for the kernel; programs keep only the arithmetic flags. The kernel stack for entries from ring 3 (TSS.RSP0 and the system call stack) follows the running thread. The kernel opens user memory only inside `stac`/`clac` brackets around its checked copies. Faults caused by a program (page faults, general protection, invalid opcodes and others) end that program only. Programs run only on CPUs known not to be affected by Meltdown (AMD, or Intel reporting `RDCL_NO`), as the kernel has no page-table isolation yet; elsewhere they are refused and the boot report says why
- The user-mode self-test moved to `kernel/selftest_user.c`, shared by all architectures, with a new program that runs a privileged instruction and must be killed (`cli` on x86_64, reading `SCTLR_EL1` on AArch64); `make BOARD=pc KERNEL_TEST=user` and the `pc-user` boot run: the same programs as on AArch64 (hello, a bad pointer and an unknown call refused, writing its own code, reading the kernel, twins in separate memory, permissions, message passing) must behave the same, twice, with no memory lost
- Programs loaded from disk on x86_64: user programs now live in `user/<arch>/` (`user/hello.S` moved to `user/aarch64/hello.S`), and `user/x86_64/hello.S` is the same HELLO.BIN for x86_64, linked by `ld.lld` straight into a flat binary and stored on the PC test disk. The PC kernel builds the program loader (`kernel/exec.c`) and starts HELLO.BIN from the first FAT32 volume once it is up, allowed to print only, and only if programs are allowed on the CPU. The `pc`, `pc-basecpu` and `pc-pci` runs check its greeting; `pc-disk` loads it twice, with and without the console permission (it must be refused printing), checks a missing file does not start and that no memory is lost
- Shell on x86_64: after HELLO.BIN the PC kernel starts the Phase 6 shell (`kernel/shell.c`) on the PS/2 keyboard, the screen and COM1, with `ls`, `cat` and `run` on the first FAT32 volume. `pc-shell` boot run: the same commands as `virt-shell`, typed on the PC keyboard, must give the same answers. The two I/O APIC report lines are now one, so the boot report still fits the screen
- Bootable PC disk image: `make BOARD=pc image` makes `build/pc/os001-pc.img`, a 64 MiB disk with a GUID Partition Table (protective MBR, primary and backup tables with their CRC-32s) and a FAT32 EFI system partition from 1 MiB holding the loader at the removable-media path and the kernel, for USB sticks; and `os001-pc.vmdk`, a VMware descriptor naming the image as its flat extent. Made by the new host tool `tools/mkdisk.c` (from UEFI 2.10, chapter 5, and the FAT32 specification), reproducible for the same inputs. `pc-image` boot run: OVMF must boot the image to the shell, and the image must be unchanged afterwards (the run gives OVMF its own variable store, as real PCs have, so it does not write an NvVars file to the partition). `board/pc/README.md` explains writing a USB stick and setting up VMware
- GPT partitions (`kernel/gpt.c`, from UEFI 2.10, chapter 5): the PC kernel reads the partition table of each disk that has no FAT32 volume of its own, and mounts the FAT32 volume in each partition. Each partition is a block device of its own (`ahci0p1`) that only reaches its own sectors. The table is untrusted: the header and entry array must match their CRC-32s, every size and position is checked against the disk, partitions must lie in the usable area without overlapping, and any error rejects the whole table; a damaged primary table falls back to the backup at the end of the disk. CRC-32 (`lib/crc32.c`) with a known-answer test in `lib_test`. New host test `tests/gpt_test.sh` on an image from `tools/mkdisk.c`: damaged and hostile tables (with recomputed checksums) must be refused. The boot image now also holds the user programs, so `pc-image` starts HELLO.BIN from the boot disk's own partition, without the test disk
- The PC boot report puts the MADT's ISA interrupt overrides on one line and the PCI device count on the PCI header line, so it still fits one screen
- SHA-3 and SHAKE (`lib/sha3.c`, from NIST FIPS 202): Keccak-f[1600], SHA3-256, SHA3-512, SHAKE128 and SHAKE256 with an incremental absorb/squeeze interface and state wiping; round constants and rotation offsets are computed with the standard's own algorithms, and nothing depends on message data but its length. Host test `tests/crypto_test.sh`: known answers, incremental against one-call output, and 1604 outputs for every message length from 0 to 400 bytes compared byte for byte with Python's hashlib. Roadmap: a post-quantum cryptography track (random number generator, ML-KEM-1024, ML-DSA-87, SLH-DSA, symmetric encryption and the kernel's crypto service)
- Cryptography policy (`docs/SECURITY.md` §7): OS-001's encryption is post-quantum from the start. ML-KEM-1024 (FIPS 203, hybrid with X25519) for key establishment, ML-DSA-87 (FIPS 204) for signatures, SLH-DSA (FIPS 205) for the boot chain; 256-bit symmetric keys only (AES-256, ChaCha20) and SHA-384/SHA-3 or stronger; written from the standards, checked against NIST's test vectors, constant time, with keys kept inside the kernel. No RSA anywhere in OS-001's own code; classical elliptic curves only inside a hybrid with ML-KEM
- Security document (`docs/SECURITY.md`): threat model, the common operating system attacks with what OS-001 does against each, how it is tested, and the known gaps in order; security rules for contributors (`CONTRIBUTING.md` §7)
- Stack canary on every board (`kernel/hardening.c`): kernels are built with `-fstack-protector-strong`, and the canary is chosen at boot from RDRAND or RNDR where the CPU has them, else from the cycle counter (reported as weak). Also `-ftrivial-auto-var-init=zero`, `-fno-strict-overflow`, `-fno-delete-null-pointer-checks`, `-Wformat=2` and `-Wvla` for every kernel
- Kernel thread stacks end in a marker that is checked at every thread switch; a thread that ran past the end of its stack halts the system. The PC kernel now starts the thread layer
- Heap: freed blocks are wiped, and a block taken from a free list must still be a free block of its class, else the system halts (heap overflow or use after free). Freeing a large block first checks that all its pages are in use (`pmm_pages_used`)
- Program output and file names listed from a disk pass printable ASCII, newline and tab only; other bytes, such as terminal escape sequences, become `?`. Program ids are never reused: when they run out, no more programs start
- The virtio input interrupt handles at most one ring's worth of events, and virtio configuration reads give up after 100 tries, so a misbehaving device cannot hold the CPU
- Self-test kernels and boot runs `smash`, `heapsmash` and `kstack` on `virt`, `rpi4` and `pc`: a stack buffer overflow, a heap overflow into a freed block and a thread stack overflow must each be caught and halt the system. The `heap` and `user` runs and the host tests also check that freed memory is wiped and control bytes are filtered
- Kernel random number generator (`include/random.h`, `kernel/random.c`): a 256-bit key turned into output by SHAKE256 and replaced after every request (fast key erasure), so a later memory leak cannot reveal earlier outputs. Entropy is counted only for sources the caller credits, at most 8 bits per byte; `random_key_bytes` refuses (and zeroes the buffer) until 256 bits are credited
- Boot seeding (`kernel/random_seed.c`): RDSEED or RDRAND on x86_64, RNDRRS or RNDR on Armv8.5 (`arch_random_strong`), and the boot loader's `/chosen/rng-seed` from the Device Tree, wiped in place after use (`fdt_chosen_property` in `lib/fdt.c`). The boot report's `Random:` line names the sources and whether keys are allowed: `virt` gets 256 bits from QEMU's device tree seed and the PC from RDSEED; the Pi 4 under QEMU and the PC's basic CPU have no strong source and refuse keys
- `tests/random_test.sh`: the generator's rules, and its outputs recomputed with Python's hashlib from the documented construction; `lib_test` checks the `/chosen` lookup (no prefix matches, no child nodes, wiping reaches the tree)
- ML-KEM building blocks (`include/lib/mlkem.h`, `lib/mlkem.c`, from NIST FIPS 203): polynomials mod q = 3329, the NTT and its inverse (Algorithms 9, 10), multiplication in NTT form (11, 12), Compress/Decompress, ByteEncode/ByteDecode (5, 6), SampleNTT (7), SamplePolyCBD (8) and PRF. Constant time: reductions use a multiplication instead of a division, and no branch or table index depends on a coefficient
- `tests/mlkem_test.sh`: the reduction for every input below 2^24, Compress/Decompress for every input and width against exact rounding and FIPS 203's error bound, NTT round trips, NTT multiplication against schoolbook multiplication mod X^256 + 1, encoding round trips, sampled coefficients below q, and sampling and NTT outputs against a second implementation in Python
- ML-KEM-1024 (`include/lib/mlkem1024.h`, `lib/mlkem1024.c`, from NIST FIPS 203, Algorithms 13 to 21): key generation from the seeds d and z, encapsulation with the encapsulation key check (7.2) and decapsulation with the decapsulation key check (7.3) and implicit rejection, which picks the real or the rejection secret without a branch. The matrix A is sampled where it is used; decapsulation, the deepest call, needs about 9.5 KiB of stack on x86_64 (measured with `-fstack-usage`), within a kernel thread's 16 KiB; every secret is wiped before returning
- `tests/vectors/mlkem1024.txt`: 28 ML-KEM-1024 cases from NIST's ACVP test files (key generation, encapsulation, decapsulation of valid and modified ciphertexts, both key checks); `mlkem_test` must reproduce every one, and a key pair made by the test must agree on the secret
- ML-DSA arithmetic (`include/lib/mldsa.h`, `lib/mldsa.c`, from NIST FIPS 204): polynomials mod q = 8380417 with a reduction that folds by 2^23 = 2^13 - 1 (mod q), the NTT and its inverse (Algorithms 41, 42), multiplication in NTT form, Power2Round, Decompose, HighBits, LowBits, MakeHint and UseHint (35 to 40). Constant time where signing handles secrets: Decompose divides by multiplying with a constant and handles the wrap-around case without a branch
- `tests/mldsa_test.sh`: Power2Round and Decompose (both gamma2 values) for every value below q against versions written straight from Algorithms 35 and 36; the hint property UseHint(MakeHint(z, r), r) = HighBits(r + z); the reduction on edge cases and a million random products; NTT round trips, multiplication against schoolbook multiplication, and the NTT against a Python implementation of Algorithm 41
- ML-DSA sampling and encoding (`lib/mldsa.c`, FIPS 204): SimpleBitPack/BitPack and their inverses (Algorithms 16 to 19), HintBitPack and HintBitUnpack (20, 21), which rejects every malformed hint encoding (positions not increasing, counts decreasing or past omega, padding not zero), RejNTTPoly for ExpandA (30, 14), RejBoundedPoly for ExpandS (31, 15), ExpandMask's polynomial (34) and SampleInBall (29)
- ML-DSA-87 key generation (`include/lib/mldsa87.h`, `lib/mldsa87.c`, FIPS 204 Algorithm 6 with pkEncode and skEncode): the matrix A is sampled entry by entry instead of being stored, t0 is reduced without a branch on its sign, and the secret seeds and vectors are wiped; about 11.5 KiB of stack. Host test `tests/mldsa87_test.sh`: 10 of NIST's ACVP ML-DSA-87 key generation vectors (`tests/vectors/mldsa87.txt`) must match byte for byte
- ML-DSA-87 signing (`lib/mldsa87.c`, FIPS 204 Algorithms 2 and 7): `mldsa87_sign` with a context string (at most 255 bytes, longer ones refused) and `mldsa87_sign_internal`, hedged with a 32-byte random value from the caller (all zero gives the deterministic variant). Only NTT(y) and NTT(c) are kept across a try; s1, s2 and t0 are decoded where needed and w is computed twice instead of being stored, so signing needs about 14 KiB of stack. The rejection checks look at every coefficient and decide once per try; y and the other secrets are wiped. `tests/mldsa87_test.sh` adds 10 of NIST's ACVP signing vectors (deterministic, hedged and internal), the ranges of z and the hint encoding of signatures made here, and the 255-byte context limit
- ML-DSA-87 verification (`lib/mldsa87.c`, FIPS 204 Algorithms 3 and 8): `mldsa87_verify` with a context string and `mldsa87_verify_internal`. The signature is untrusted input: its hint encoding and z are checked before anything else, a context over 255 bytes makes it invalid, and w1' is recomputed row by row (about 14 KiB of stack). Hint unpacking is split into a validity check and a per-polynomial step (`mldsa_hint_valid`, `mldsa_hint_row`) so verification needs only one hint polynomial at a time. `tests/mldsa87_test.sh` adds 13 of NIST's ACVP verification vectors (valid signatures; modified messages, c~, z and hints) and checks that signatures made here verify and fail after any change: message, context, key, any bit of the signature, z at gamma1 - beta, non-zero hint padding, a hint count past omega
- NVMe controller driver (`drivers/nvme/`, from the NVM Express Base Specification 2.0): the `pc` kernel takes over NVMe SSDs found over PCI (class 01.08.02), resets the controller, sets up the admin queue pair (polled, interrupts masked) and identifies the controller and its first active namespace; the boot report shows the model, size, namespace and block size, and nothing when there is no NVMe controller. The controller only ever gets three pages of memory; each completion's command identifier and status, and the identify data (namespace count and number, block format, size) are checked, every wait has a time limit, and a controller whose command fails is not used again. New boot run `pc-nvme` with QEMU's NVMe device. `mmio_barrier` and `mmio_order` now also build for x86_64
- NVMe reads: the driver creates one I/O queue pair and registers the namespace as a read-only block device (`nvme0`, ...), reading a page at a time into its bounce page and copying out, with its own range check; the `pc` kernel mounts FAT32 volumes on NVMe SSDs and in their GPT partitions like on SATA disks. The boot run `pc-nvme` now puts a copy of the boot image on QEMU's NVMe SSD: its GPT must be found and its partition mounted as `nvme0p1`, and the image must stay unchanged
- xHCI USB host controller driver (`drivers/xhci/`, from the xHCI 1.2 specification): the `pc` kernel takes over xHCI controllers found over PCI (class 0C.03.30): the register block is sized from the BAR and every register used must lie inside it; the controller is taken from the firmware (USB legacy support, its SMIs turned off), reset, given its device context table, scratchpad pages, command ring and one event ring (interrupts off, polled), started, and must complete a No Op command; the ports with a device are reported with their speed, and nothing when there is no xHCI controller. New boot run `pc-usb` with QEMU's xHCI controller, a USB keyboard and a tablet
- USB device enumeration (`drivers/xhci/`, xHCI 1.2 4.3 and USB 2.0 chapter 9): each port with a device is reset if it needs it, a device slot is enabled, the device addressed, and its device descriptor read with a control transfer (first 8 bytes, the default endpoint's packet size corrected with Evaluate Context if needed, then all 18). The descriptor is untrusted: its type, length and packet size are checked, and a device that fails is given back its slot and pages. The boot report lists each device's port, speed, vendor and product, USB version and class. `pc-usb` adds a full-speed (USB 1.1) keyboard. Not testable with QEMU's devices, which always answer correctly: the checks against a device that lies in its descriptor or a controller that names the wrong slot
- USB keyboards (`drivers/usb/hid.c`, `drivers/xhci/`, from USB HID 1.11 appendix B, the HID Usage Tables 1.12 and xHCI 1.2 4.6.6 and 4.11.4): a device with a boot keyboard interface has its configuration descriptor read and searched (every descriptor must lie inside what was read and inside the configuration's own length; lengths of 0 and 1, short descriptors, OUT, bulk and zero-size endpoints and alternate settings are refused), its interrupt IN endpoint configured with Configure Endpoint, its configuration selected and the boot protocol set. Its 8-byte reports are compared with the previous one and turned into presses and releases of the keyboard layer's key codes; short reports, "rollover" reports and usages that are not keys are ignored. The event ring is read on every timer tick (a new `time_set_poll` hook) once the devices are set up. The boot report marks keyboards. New host test `usbhid_test` (usages, reports, and hostile descriptors, including every value in every byte and a copy of a valid keyboard placed just past the end of what was read) and boot run `pc-usbkbd`: a PC without PS/2 (QEMU's `i8042=off`) with a high-speed and a full-speed USB keyboard, where a typed line must come back exactly. `tests/send_keys.py` can type key by key with pauses (`slow`), as a polled keyboard needs. Roadmap: the mouse becomes its own step. Not testable in QEMU, whose controller and keyboards accept them either way: the slot context's entry count in Configure Endpoint, the endpoint interval, and the boot protocol request (QEMU's keyboards send the same reports in both protocols)
- `mldsa_test` checks packing round trips for every range ML-DSA uses, hint packing on a known set and each malformed case on its own, and compares all samplers and BitPack with a Python implementation of the same algorithms

### Fixed
- Tests: the deliberate-break checks run this week had passed their test command to the shell as a file name, so every one reported a caught failure without running. Rerun properly, they found gaps that are now closed: `mldsa_test` checks the norm bound at its edges (`mldsa_norm_at_least`, moved to `lib/mldsa.c`), `mldsa87_test` signs and verifies 300 messages (exercising the hint count limit) and shows that a 256-byte context cannot pass as another message, and the disk self-test reads 20 sectors from sector 0 (data, not zeros) and also checks every NVMe SSD, which the `pc-nvme` run now uses
- The first program could print in the middle of the kernel's `Exec:` line on the ARM boards: the line was printed after the program was started, and a timer tick could run the program first (seen once in CI on `rpi4`). The kernel now prints `Exec:   starting HELLO.BIN from <disk>` before the program exists, as on `pc`, and the boot test checks the whole line

### Security
- `cat` in the shell printed files byte for byte, so a file on a hostile disk could send terminal control sequences (clear the screen, move the cursor, fake kernel messages). File contents now pass the same filter as program output (`console_write_untrusted` in `kernel/console.c`, shared by both): printable ASCII, newline and tab; anything else becomes `?`. New test file `tests/disk/CONTROL.TXT` holds ESC and BEL bytes, and every shell run checks they come out as `?`

### Planned
- Phase 7 (v0.7.0): x86_64 PCs with UEFI boot, in VMware Workstation and on a real laptop

## [0.6.0] - 2026-12-01

Screen and input: both boards draw on a screen (QEMU's ramfb on `virt`, the firmware
framebuffer on the Pi), the kernel shows its console there in the OS-001 font, reads a virtio
keyboard on `virt`, and gives a simple shell to list and print files and run programs from disk.

### Added
- Framebuffer layer (`include/fb.h`, `kernel/fb.c`): a board registers its screen (`fb_register`); the kernel fills rectangles on it
- QEMU `fw_cfg` driver (`drivers/fw_cfg/`, from QEMU's fw_cfg specification): signature and DMA feature check, file directory lookup, DMA writes
- QEMU `ramfb` display driver (`drivers/ramfb/`): a 1024x768 XRGB8888 framebuffer in RAM handed to the display through `fw_cfg`. `virt` finds `fw_cfg` in the Device Tree and reports the screen (`Screen: 1024x768 ramfb, 32-bit pixels at ...`); `make run` and the boot tests add `-device ramfb`
- VideoCore mailbox driver (`drivers/bcm_mbox/`, from the Raspberry Pi firmware wiki's mailbox and property interface pages): property messages to the GPU firmware, with cache maintenance so it also works on real hardware; asks for a 1024x768, 32-bit framebuffer and accepts it only if every setting was granted. `rpi4` reports it (`Screen: 1024x768 firmware framebuffer, 32-bit pixels at ...`)
- `arch_mmu_map_kernel` / `vm_map_framebuffer`: map memory outside RAM (the Pi's framebuffer in GPU memory) after the MMU is on, as a new memory type for screens (normal, uncached, writes combined, never executed); refused if any page is already mapped or a program's address space exists. `arch_dcache_flush` writes back and invalidates a range for devices that do not see the caches
- The OS-001 bitmap font (`lib/font.c`): our own 5x8 glyphs for printable ASCII, written as `#`/`.` pictures in the source; other characters show as a box
- Text console on the screen (`include/fbcon.h`, `kernel/fbcon.c`): 85x38 characters at 1024x768 (each font pixel drawn 2x2), light gray on dark blue, with line wrap, tab stops, backspace and scrolling. Kernel console output goes to the screen as well as the serial port; output from before the screen exists is kept (the last 4 KiB) and shown first, so the screen shows the whole boot (`Console: 85x38 characters on the screen`)
- `tests/fbcon_test.sh`: host tests for the font (every glyph drawn, all different, capitals on the baseline) and the console (text, wrap, carriage return, tab, backspace, scrolling, nothing drawn outside the cells); the same program renders reference screens as PPM files
- Keyboard input (`include/keyboard.h`, `kernel/keyboard.c`): keyboard drivers report key codes (the evdev numbering virtio-input uses); the kernel turns them into characters, US layout, with Shift, Caps Lock and Ctrl, and buffers them for `keyboard_getc`
- virtio keyboard driver (`drivers/virtio/virtio_input.c`, virtio 1.2 section 5.8): checks the input device reports letter keys, reads its name, keeps its event queue full and turns its interrupts into key events. `virt` reports it (`Keys:   QEMU Virtio Keyboard at ..., irq 78`); `make run` and the boot tests add `-device virtio-keyboard-device`
- `virt-keyboard` boot run (`make KERNEL_TEST=keyboard`): `tests/send_keys.py` types a line with capitals and shifted symbols through QMP once the kernel is ready, and the kernel must read it back exactly
- Kernel shell (`include/shell.h`, `kernel/shell.c`): after boot the normal kernel runs `HELLO.BIN`, waits for it to end, then gives the `os-001> ` prompt, reading lines from the keyboard and the serial console with echo and Backspace. Commands: `help`, `version`, `uptime`, `mem`, `echo`, `ls`, `cat FILE` and `run PROGRAM [N]` (runs a program from the disk with only the console permission and reports its exit code)
- `fat32_readdir`: lists the root directory in order, `HELLO.TXT` style names; it and `fat32_find` share one directory walk. Host tests list the test volume, compare each entry with `fat32_find`, and check a failing disk and a looping directory
- `virt-shell` boot run: types `version`, `ls`, `cat HELLO.TXT`, `run HELLO.BIN 41`, an `echo` corrected with Backspace and an unknown command at the shell through QMP, and checks every answer; every normal boot run must reach the prompt
- `tests/screen_check.py`: takes a screen dump of a running QEMU through QMP and checks its size, pixel colors, and rows against a reference image. The `virt`, `virt-el2` and `rpi4` boot runs compare the first three console lines with the host's rendering pixel for pixel

### Changed
- Version string set to `0.6.0`
- The virtio transport code shared by the block and input drivers (registers, feature negotiation, queue setup) moved into `drivers/virtio/virtio_mmio.h`
- The heap self-test counts objects and pages relative to its start, since the kernel now holds heap memory of its own (the screen console's text)

- Roadmap: the x86_64 port moves up to Phase 7 (v0.7.0), right after screen and input, aiming first at a VMware Workstation virtual PC and then an ASUS ROG Zephyrus laptop; SMP moves to Phase 8

## [0.5.0] - 2026-11-30

Storage: the kernel finds and drives a disk on both boards (a virtio disk on QEMU `virt`, the SD
card on the Raspberry Pi 4) behind one block device layer, mounts a FAT32 volume, reads files
from it, and loads a program from disk and runs it as a user process.

### Added
- Device lookup in the Device Tree: `fdt_find_compatible` returns every enabled node with a given `compatible` string, with its first `reg` range (read with its parent's cell sizes) and interrupt cells
- virtio-mmio driver (`drivers/virtio/`, from OASIS virtio 1.2, section 4.2): checks each slot's magic and version (only the modern interface), resets a block device, negotiates features (`VERSION_1`, read-only flag) and reads its capacity
- `hal_devices_init`: each board sets up its other devices after the kernel core is up. `virt` finds its 32 virtio slots in the Device Tree and reports the disk (`Disk:   virtio block device at ..., irq 79, 2048 sectors (1024 KiB)`), skipping any slot outside the mapped device range; `rpi4` has none yet
- `make run` and the boot tests give both boards a 64 MiB FAT32 test disk (`build/<board>/disk.img`, made by the Makefile with `tests/mkfat32.c`): a virtio disk on `virt`, an SD card on `rpi4`; every boot run checks it is found. The disk self-test checks the FAT32 boot sector
- virtio-blk reads and writes (`virtio_blk_rw`): a split virtqueue of 8 entries in one page (spec 2.7), each request a chain of header, data and status (5.2.6), polled to completion; a request the device never answers marks the device failed
- Block device layer (`include/block.h`, `kernel/block.c`): drivers register disks (`block_register`); `block_read` / `block_write` check ranges and read-only disks once for every driver. The `virt` disk is registered as `vda`
- `virt-disk` boot run (`make KERNEL_TEST=disk`): reads the test disk's signature, writes three sectors at its end and reads them back, and checks out-of-range requests are refused
- SD host controller driver (`drivers/sdhci/`, from the SD Association's simplified Host Controller and Physical Layer specifications): resets the controller, powers the bus, runs the 400 kHz identification clock and identifies the card (CMD0, CMD8, ACMD41, CMD2, CMD3, CMD9, CMD7), reading its capacity from either CSD version. Registers are accessed 32 bits at a time, as the BCM2711 requires
- `rpi4` looks for an SD card on EMMC2 (the Pi 4's card slot) and then the older EMMC controller (where QEMU attaches it) and reports it (`Disk:   SD card (SDSC) at ..., 2048 sectors (1024 KiB)`)
- SD card block reads and writes (`sdhci_rw`): one block per command (CMD17, CMD24) through the buffer data port, polled; byte addresses for SDSC cards and block addresses for SDHC/SDXC; after an error the command and data lines are reset. The clock goes up to 25 MHz once the card is identified. The card is registered as `sd0`
- `rpi4-disk` boot run: the disk self-test now runs on the SD card too
- The disk boot runs also check the host's disk image file: the sectors the self-test wrote must be at its end, so a driver that writes to the wrong place cannot pass by reading its own mistake back
- `tests/mkfat32.c`: host tool (from Microsoft's FAT32 specification, version 1.03) that builds the test disk as a FAT32 file system holding the files in `tests/disk/` (`HELLO.TXT`, and `NOTES.TXT` spanning several clusters), written sparse; it leaves the last sectors outside the file system for the disk self-test. macOS `fsck_msdos` reports the image clean
- Read-only FAT32 (`fs/fat32.c`, from Microsoft's FAT32 specification, version 1.03): `fat32_mount` checks the boot sector, `fat32_find` looks up an 8.3 name (any letter case) in the root directory, `fat32_read` reads any byte range of a file by following its cluster chain. Values from the disk are checked before use, so a damaged volume makes a call fail instead of reading outside the volume or looping. The kernel mounts the first disk at boot (`FS:     FAT32 volume "OS-001 TEST" on vda`)
- The disk boot runs read `HELLO.TXT` and `NOTES.TXT` from the test disk, whole and in 100-byte pieces, and check their sizes and Adler-32 checksums against the files in `tests/disk/`
- `tests/fat32_test.sh`: host tests for the FAT32 reader on a volume made by `mkfat32`. Every file is read in pieces of every length from 1 to 1025 bytes; damaged boot sectors are refused, and broken or looping cluster chains, bad names and disk errors make calls fail
- User programs on disk (`user/`): each `user/<name>.S` is assembled into a flat binary `<NAME>.BIN` and stored on the test disk. The first is `HELLO.BIN`, which prints a greeting and exits with its argument plus one
- Program loading (`include/exec.h`, `kernel/exec.c`): `exec_file` reads a program file from a FAT32 volume and starts it with `user_spawn` in its own address space, with the permissions it is given; missing, empty, too-large files and directories are refused. A normal kernel starts `HELLO.BIN` from the boot disk once it is up (`Exec:   HELLO.BIN started from vda as program 1`)
- The disk boot runs load `HELLO.BIN` from disk twice: with the console permission it prints and exits with the expected code; without it, it is refused printing but still runs. A missing program does not start and no memory is lost
- Host tests for device lookup: a disabled node, a second compatible string, a bus with 32-bit cells, a device with a child node, and a prefix that must not match

### Changed
- Version string set to `0.5.0`
- Self-test kernels are also built with `KERNEL_SELFTEST` defined, so the normal kernel's boot-time program is left out of them
- QEMU `virt` runs use the modern virtio-mmio interface (`-global virtio-mmio.force-legacy=false`)

## [0.4.0] - 2026-11-27

Processes and permissions: the kernel runs preemptively scheduled threads and user programs at
EL0, each in its own address space, reaching the kernel only through system calls. Every program
holds a set of permissions the kernel checks and can only give up, and programs talk to each
other by synchronous message passing.

### Added
- Progress report for 2026-11-26 (`docs/progress/2026-11-26.md`)
- Kernel threads (`kernel/thread.c`): `thread_create`, `thread_yield`, `thread_exit` with a FIFO run queue; the boot code becomes thread 0 ("main"); each thread gets a 16 KB stack from the heap, freed after it exits. Threads can also give up the CPU early with `thread_yield`
- AArch64 context switch (`arch/aarch64/context.S`): saves only the AAPCS64 callee-saved registers (x19-x30) on the outgoing thread's stack, so a parked thread is one stack pointer; `arch_irq_save` / `arch_irq_restore`
- Preemptive round-robin scheduling: each thread gets a slice of 2 timer ticks (20 ms); when it runs out, the switch happens at the end of interrupt handling, after every interrupt is completed, on the interrupted thread's own stack (`thread_tick`, `thread_preempt`)
- `virt-sched` / `rpi4-sched` boot runs: three threads that never yield must each get regular turns from the timer, then stop and be freed
- User mode (`kernel/user.c`): `user_spawn` copies a position-independent program into fresh pages mapped at a user address (read and execute for the program, never executed by the kernel), gives it a stack page and runs it at EL0 in its own thread. Each program runs in its own address space
- System calls through `svc` (`include/syscall.h`): `write`, `exit`, `yield`; every pointer is checked against the caller's own pages (`-EFAULT`), unknown numbers return `-ENOSYS`. A fault in a user program kills only that program and frees its pages; interrupts and preemption work while user code runs (each thread's `SP_EL0` travels in its exception frame)
- Per-process address spaces: each program gets its own top-level page table that shares the kernel's mappings, plus its own user tables, all freed when it ends. Every program now uses the same layout (code at 256 GB, stack at the top of a 1 GB window). User pages are non-global and each space has its own ASID (`TTBR0_EL1[63:48]`), so switching threads switches page tables without flushing the TLB; an ending space's ASID is flushed before reuse (`arch_mmu_space_create`, `arch_mmu_space_destroy`, `arch_mmu_switch`)
- `user_spawn` passes an argument to the program in x0; `thread_create_user` sets a thread's program and address space before it can run
- `arch_mmu_map_user`, `arch_mmu_unmap_user` (with TLB invalidation), `arch_sync_icache`, `arch_enter_user`; `console_write`
- `virt-user` / `rpi4-user` boot runs: a program says hello, yields, has a bad pointer and an unknown call refused and exits with code 7; programs that write their own code or read kernel memory are killed; two copies of one program at the same addresses keep separate memory; two rounds leave no pages, page tables or heap memory behind
- Per-process permissions (`include/perm.h`, `kernel/perm.c`): each program holds a set of permissions (console, files, network, camera, microphone) given when it is started (`user_spawn` now takes the set; unknown bits are ignored). `write` needs the console permission and returns `-EPERM` without it; every refusal is reported on the console (`perm: thread N (name) denied console`)
- System calls `perm_get` (3) and `perm_drop` (4): a program can give permissions up for good but never gain one back, following Capsicum's capability mode
- The `virt-user` / `rpi4-user` boot runs also start a program with only the console permission (plus an unknown bit), which gives it up, is refused printing, and cannot get it back
- Message passing between programs (`kernel/ipc.c`, `include/ipc.h`): synchronous `send(pid, w0, w1)` and `recv()` with two-word messages in registers, following L4 (Liedtke 1993): no kernel buffering, no allocation, no timeouts. The kernel stamps each message with the sender's id so it cannot be forged; senders queue first come, first served; a send to a program that ends before receiving fails with `-ESRCH`, a send to itself with `-EDEADLK`. Every program gets a unique id (`getpid`, system call 7)
- Blocking threads: `thread_block` / `thread_wake`
- The `virt-user` / `rpi4-user` boot runs also run a server that answers two clients by message (each reply must reach the right client) and a send to a program that ends without receiving
- `virt-thread` / `rpi4-thread` boot runs: three threads must run in turn (ABCABCABC), keep their registers across switches and be freed on exit

### Changed
- `user_syscall` takes the saved argument registers, so a system call can return more than one value

### Fixed
- Assembly files now see `-DKERNEL_TEST_<name>` like C files (`ASFLAGS` follows `CFLAGS`)

## [0.3.0] - 2026-11-26

Memory: the kernel finds its RAM in the Device Tree, hands it out in 4 KB pages, runs with the
MMU and caches on under a least-privilege mapping (code read-only, data never executable, NULL
unmapped) and has a heap with `kmalloc` / `kfree`.

### Added
- RAM discovery from the Device Tree: Flattened Devicetree reader `lib/fdt.c` (written from the Devicetree Specification v0.4, chapter 5) and `kernel/mem.c`; the banner lists every RAM range and the total
- arm64 kernel image header at the start of the image: QEMU and the Pi firmware load it as a kernel and pass the Device Tree address in x0
- `board/rpi4/qemu.dts`, built with `dtc` into `build/rpi4/qemu.dtb` for QEMU runs (QEMU raspi4b only passes a DTB when given one)
- Host unit tests for the Device Tree reader (`tests/fdt_test.dts`); boot tests check the RAM each board reports
- Physical page allocator `kernel/pmm.c`: one bitmap bit per 4 KB page, placed in free RAM; single pages by next-fit, contiguous runs, double and misaligned frees refused. It manages all RAM except the kernel image, the memory below it (loader stubs and the Pi spin table), the Device Tree and its `/memreserve/` entries; the banner prints the free and total page counts
- `fdt_reserved_regions`: reads the Device Tree memory reservation block (Devicetree Specification v0.4, section 5.3)
- Page allocator tests: host unit tests on fake RAM with two ranges, a gap and unaligned reserved ranges; `virt-pmm` and `rpi4-pmm` boot runs take every free page, write it and return it
- MMU on (`arch/aarch64/mmu.c`, `kernel/vm.c`): 4 KB granule, 39-bit identity map built from the page allocator, RAM as cached normal memory, device registers as uncached Device-nGnRnE and never executable, everything else unmapped; data and instruction caches on. Ranges use the largest block that fits (1 GB, 2 MB, 4 KB), so virt needs 2 table pages and the Pi 3. The banner prints an `MMU:` line
- Kernel mapped with least privilege: code read-only and executable, constants read-only, data and all other RAM never executable, page 0 unmapped so NULL pointers fault; `SCTLR_EL1.WXN` makes every writable mapping non-executable as a second line of defence. The linker script exports `kernel_rodata_start` and `kernel_data_start`
- Boot runs `rodata`, `nx` and `null` on both boards: writing a constant, jumping into data and reading address 0 must each be reported with the right fault and address
- Kernel heap `kernel/heap.c`: `kmalloc`, `kzalloc` and `kfree` with 16-byte alignment. Seven size classes (32 to 2048-byte blocks) carved from pages, after Bonwick's slab allocator (USENIX 1994); larger requests get whole contiguous pages. A header on every block lets `kfree` work without a size and refuse double or foreign frees
- Heap tests: host unit tests (class layout, reuse, zeroing, refused frees, exhaustion) and `virt-heap` / `rpi4-heap` boot runs (512 objects of every size, twice, with pattern checks and page reuse)
- `hal_mmio_ranges`: each board lists its device register ranges for the MMU
- Progress report for 2026-11-25 (`docs/progress/2026-11-25.md`) covering the whole first working day

### Changed
- QEMU runs and boot tests use the raw `kernel8.img` on both boards (the ELF is still built for debugging)
- `dtc` is now a build requirement; CI installs `device-tree-compiler`
- The abort self-test now loads from an unmapped address and expects a level 1 translation fault (a misaligned load no longer faults once RAM is normal memory)

## [0.2.0] - 2026-11-25

Exceptions and time: the kernel runs at EL1 on both boards, reports any CPU exception with a
decoded register dump, handles interrupts through the GIC and keeps a 100 Hz tick.

### Added
- Boot drops from EL2 to EL1 when the loader enters at EL2 (Pi 4 firmware, QEMU `raspi4b`, `virt` with virtualization): EL1 runs AArch64 with no traps to EL2, timer and counter usable from EL1, interrupts masked
- AArch64 system register constants (`include/arch/aarch64/sysregs.h`) and architecture interface `include/arch.h` (`arch_current_el`); the boot banner shows the exception level
- Boot test checks the kernel runs at EL1 and adds a `virt-el2` run that enters at EL2
- EL1 exception vector table (`arch/aarch64/vectors.S`): every exception saves a full register frame and calls a C handler; unexpected exceptions print their type, ESR (with decoded exception class), ELR, FAR, SPSR and x0-x30, then halt the core
- `arch_exception_init`, `arch_halt` in the architecture interface; `TRAP()` in `compiler.h`
- Kernel self-tests built with `make KERNEL_TEST=<name>` into `build/<board>-test-<name>/`; first one, `fault`, raises a breakpoint after boot
- Boot test runs `virt-fault` and `rpi4-fault` and checks the exception report
- GICv2 interrupt controller driver (`drivers/gicv2/`, from Arm IHI 0048B): distributor and CPU interface reset, enable/disable, acknowledge/end-of-interrupt, SGIs; used for QEMU `virt` (GICv2 at 0x08000000) and the Pi 4 GIC-400 (0xFF840000)
- HAL interrupt API (`hal_irq_enable`, `hal_irq_disable`, `hal_irq_claim`, `hal_irq_complete`) and kernel IRQ dispatch with a per-interrupt handler table (`kernel/irq.c`, `irq_register`)
- IRQ exceptions are dispatched and return to the interrupted code; `arch_irq_enable`, `arch_irq_disable`, `arch_wait_for_interrupt`; IRQs are unmasked after boot
- Self-test `KERNEL_TEST=irq` and boot-test runs `virt-irq`, `rpi4-irq`: a software interrupt must arrive through the GIC and return
- Arm generic timer driver (`drivers/arm_gtimer/`): EL1 physical timer, drift-free periodic deadlines, system counter read-out; HAL timer/counter API (`hal_timer_*`, `hal_counter`, `hal_counter_freq`) on both boards (timer interrupt ID 30)
- Kernel time (`kernel/time.c`): 100 Hz tick counter and uptime in milliseconds from the hardware counter; the banner shows tick rate and counter frequency
- `kernel_main` no longer returns: after boot it sleeps in `wfi` waiting for interrupts
- Self-test `KERNEL_TEST=timer` and boot-test runs `virt-timer`, `rpi4-timer`: 50 ticks must take 500 ms (within 10%) by the hardware counter
- Exception reports decode the fault status code of instruction and data aborts (translation, access flag, permission, external, alignment)
- Self-test `KERNEL_TEST=abort` and boot-test runs `virt-abort`, `rpi4-abort`: a misaligned load must be reported as an alignment-fault data abort with FAR equal to the address
- IRQ self-test also checks that an interrupt without a handler is reported once and disabled; `hal_irq_raise` (SGI or software set-pending), `hal_irq_count`, `gicv2_set_pending`, `irq_unhandled_count`, `HIDE_VALUE()`
- Test overview in `tests/README.md`

## [0.1.0] - 2026-11-25

First boot: OS-001 boots on QEMU `virt` and Raspberry Pi 4 (`raspi4b`) and prints its banner over the PL011 UART.

### Added
- Roadmap ([docs/ROADMAP.md](docs/ROADMAP.md)): phases 1-7 broken into small steps
- Branch workflow: daily work on `dev`, finished and tested phases merged to `main`
- Contribution rules ([CONTRIBUTING.md](CONTRIBUTING.md)): from-scratch originality policy, author header on every file, C17 code style, industry-standard Makefile conventions, testing and git workflow
- `.editorconfig` and `.clang-format` shared editor and formatting settings
- Daily progress reports in `docs/progress/`
- README: project timeline (2024 – present) and copyright line
- Research foundations ([docs/RESEARCH.md](docs/RESEARCH.md)): 26 verified papers mapped to OS-001 subsystems and roadmap phases
- Source folder structure (`arch/`, `board/`, `kernel/`, `drivers/`, `lib/`, `include/`, `tests/`), each with a README describing what belongs there
- `Makefile`: out-of-tree builds in `build/<board>/`, `BOARD`, `CROSS_COMPILE`, `V=1`, `CFLAGS_EXTRA`, `-MMD -MP` header dependencies, `-Werror`, reproducible output (`-ffile-prefix-map`, no build ID), per-board driver selection via `board/<board>/board.mk`; targets `all run debug test format check-format clean distclean help`
- Base headers: `include/types.h` (fixed-width types with size checks), `include/compiler.h` (attribute and helper macros), `include/mmio.h` (8/16/32/64-bit MMIO accessors and barriers)
- Linker scripts: shared AArch64 layout `arch/aarch64/kernel.ld` (page-aligned sections, separate R-X / R / RW segments, 16 KB boot stack, `bss_start`/`bss_end` symbols) included by `board/virt/linker.ld` (0x40080000) and `board/rpi4/linker.ld` (0x80000); linker warnings are fatal
- `arch/aarch64/boot.S`: parks secondary cores, sets the boot stack, clears `.bss`, passes the Device Tree address to `kernel_main`
- HAL interface `include/hal.h`: `hal_init`, `hal_console_putc`, `hal_console_getc`
- PL011 UART driver (`drivers/pl011/`): polled 8N1, baud divisor from the reference clock; HAL for `board/virt` (UART at 0x09000000) and `board/rpi4` (UART at 0xFE201000, GPIO 14/15 routed to UART0); `kernel_main` calls `hal_init`
- `lib/`: `memset`, `memcpy`, `strlen` and `kprintf` (`%s %c %d %u %x %p %%`, `l` modifier, field width and zero padding) with an output sink set by the kernel
- Host unit tests for `lib/` (`tests/lib_test.sh`), run by `make test`
- Boot banner: `kernel_main` prints the OS-001 version, board, kernel image range, Device Tree address and "Hello from OS-001!"; kernel console (`kernel/console.c`) and `hal_board_name`
- Boot test `tests/boot_test.sh`: builds each board, boots it headless in QEMU and checks the banner; `make test` runs it
- GitHub Actions CI (`.github/workflows/ci.yml`): in Debian trixie (QEMU 10), format check, build both boards with `aarch64-linux-gnu-`, `make test`; boot logs uploaded
- `include/kernel.h` and a minimal `kernel/main.c` (`kernel_main` entry point)
- Vision: OS-001 is both a complete normal OS and a human-AI system ([docs/VISION.md](docs/VISION.md))

### Changed
- Working hours for daily progress reports: Monday to Friday, 5 PM to 11:59 PM
- File header now records the date each file was first written (`Date: YYYY-MM-DD` above `Authors`)

### Fixed
- Linux cross toolchain (`aarch64-linux-gnu-`): `.bss` and the boot stack are placed in the RW segment, so no empty segment is emitted at address 0
- QEMU `virt` runs with `-nic none`: no network card (and no option ROM) is needed yet
- Host unit test builds cleanly with GCC's format checker

## [0.0.1] - 2026-11-25

### Added
- Project vision ([docs/VISION.md](docs/VISION.md)): an AI-native, private, lightweight desktop OS with on-device AI, no telemetry, and tiered hardware support
- Hardware targets and requirements ([docs/HARDWARE.md](docs/HARDWARE.md)): Raspberry Pi and QEMU first, then x86_64 PCs; Apple Silicon Macs supported as a VM guest only
- `README.md`, `AUTHORS`, `.gitignore`
- This changelog

[Unreleased]: https://github.com/sokpheng001/desktop-latop-OS/compare/v0.6.0...HEAD
[0.6.0]: https://github.com/sokpheng001/desktop-latop-OS/compare/v0.5.0...v0.6.0
[0.5.0]: https://github.com/sokpheng001/desktop-latop-OS/compare/v0.4.0...v0.5.0
[0.4.0]: https://github.com/sokpheng001/desktop-latop-OS/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/sokpheng001/desktop-latop-OS/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/sokpheng001/desktop-latop-OS/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/sokpheng001/desktop-latop-OS/compare/v0.0.1...v0.1.0
[0.0.1]: https://github.com/sokpheng001/desktop-latop-OS/releases/tag/v0.0.1
