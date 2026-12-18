<!--
  Project: Wyrm OS
  Date: 2026-12-03
  Authors: kwan, oda, sokpheng001
-->

# Wyrm OS: Security

Wyrm OS is meant to be private by design (see [VISION.md](VISION.md)), so the kernel has to
protect itself and every program from every other program. This document lists the
attacks that most often break operating systems and, for each one, what Wyrm OS does against
it today, how that is tested, and what is still missing. Update it whenever a protection is
added or a new gap is found ([CONTRIBUTING.md](../CONTRIBUTING.md) §7).

## Threat model

- **User programs are hostile.** Any program may pass bad pointers, sizes and system call
  numbers, try to read or write other programs' memory or the kernel's, or try to use up
  memory or the CPU.
- **Everything from outside the kernel is untrusted.** This covers firmware tables (ACPI,
  device tree, the UEFI memory map), the loader's boot information, disks and the file
  systems on them, and device registers and the data devices send.
- **Not covered yet:** someone with physical access to the running machine, a malicious
  device with DMA access (no IOMMU yet), and firmware that is itself compromised.

Principles:
- **Least privilege:** every page gets only the access it needs. Every program holds only
  the permissions it was given, and it can give them up but never gain them back.
- **Check before use:** check outside data before using it, with arithmetic that cannot
  overflow.
- **Fail closed:** refuse a request when in doubt. When the kernel finds its own memory
  damaged, it halts instead of running on.
- **Prove it:** each protection has a self-test that makes the mistake it guards against.
  Each test is checked once with the protection switched off, and it must then fail.

Status: **Protected**: in place and tested. **Partial**: in place with a known limit.
**Gap**: not done yet.

## 1. Kernel memory safety

| Attack | What Wyrm OS does | Status | Test |
|---|---|---|---|
| Stack buffer overflow that overwrites a return address | Stack canary: every function with a local array or address-taken local is checked on return (`-fstack-protector-strong`, `kernel/hardening.c`). The value is chosen at boot and its low byte is 0, so a string copy cannot write it back | Protected (but see weak entropy, §6) | `smash` on all boards |
| Injected code (writing code, then running it) | Write XOR execute: kernel code is read-only, everything writable is never executable (ARM also with `SCTLR_EL1.WXN`) | Protected | `rodata`, `nx` on all boards |
| Heap overflow, use after free, double free | Every block has a header; double and foreign frees are refused; a block taken from a free list must still be a free block of its class, or the system halts; freed blocks are wiped | Protected | `heap`, `heapsmash`, `lib_test` |
| Kernel stack overflow | x86_64: guard page below the boot stack. All threads: an end-of-stack marker checked at every thread switch | Partial: the marker detects the overflow after it happened. Guard pages below thread stacks are a gap | `pc-guard`, `pc-stack`, `kstack` on all boards |
| Uninitialised memory leaking old data | Local variables start at zero (`-ftrivial-auto-var-init=zero`). Program pages and stacks are zeroed, freed heap memory is wiped, and registers are cleared before a program starts | Protected | `heap`, `user` |
| NULL pointer dereference | Page 0 is never mapped. The compiler may not drop NULL checks (`-fno-delete-null-pointer-checks`) | Protected | `null` on all boards |
| Integer overflow in size checks | Range checks are written so they cannot wrap (`user_range_ok`, FAT32, `kmalloc`). `-fno-strict-overflow` stops the compiler from deleting overflow checks | Protected where reviewed | `fat32_test`, `lib_test`, `user` |
| Format string attacks | `kprintf` takes literal formats only (`-Wformat=2`, format attribute); outside text is printed as an argument | Protected (at build time) | build |
| Variable-length arrays sized by an attacker | Not allowed (`-Wvla`) | Protected (at build time) | build |

## 2. The system call boundary

| Attack | What Wyrm OS does | Status | Test |
|---|---|---|---|
| Kernel tricked into reading or writing through a program's pointer (confused deputy) | Every pointer and length is checked against the calling program's own pages before use, including wrap-around | Protected | `user` (bad pointer refused) |
| Kernel running or reading user memory (ret2usr) | User pages are never executable by the kernel (ARM `PXN`, x86 `SMEP`). x86: `SMAP` blocks kernel access to user pages | Partial: ARM `PAN` needs Armv8.1, and the Cortex-A72 is Armv8.0. The kernel only reads user memory after the range check | `user`, `pc` (SMEP/SMAP on) |
| Memory changed between check and use (TOCTOU) | One core: a program cannot run while the kernel handles its call | Protected for now. Becomes a gap with SMP: copy user data in once, then check it | — |
| Unknown or malformed system calls | Unknown numbers return `ENOSYS`; arguments are checked per call | Protected | `user` |
| Kernel data left in registers | Registers are cleared on entry to a program; system calls return only their results | Protected | `user` |
| Program switching off kernel protections through flags (x86: `AC` disables SMAP, `IOPL` allows `cli`, `TF` single-steps the kernel) | `SYSCALL` clears IF, TF, DF, NT, AC and IOPL on entry; on return a program keeps only the arithmetic flags; programs start with IOPL 0 | Protected | `pc-user` (priv) |
| Return to ring 3 used to run kernel code (`SYSRET` with a non-canonical address faults in ring 0, CVE-2012-0217) | The kernel always returns with `IRETQ`, which checks the frame in ring 3 | Protected | `pc-user` |
| Privileged instructions in a program | The CPU refuses them (x86 `#GP`, ARM undefined instruction) and the program is ended | Protected | `user` (priv) on all boards |
| Meltdown (a program reading kernel memory through the cache) | Programs run only on CPUs not affected (AMD; Intel with `RDCL_NO`); elsewhere they are refused | Protected (by refusing). Gap: kernel page-table isolation, so affected Intel CPUs can run programs | every `pc` run reports the decision |
| Gaining permissions | Permissions can only be dropped; there is no call that adds one | Protected | `user` (perm) |
| Faking messages from another program | The kernel stamps every message with the sender's id; ids are never reused, and when they run out, no more programs start | Protected | `user` (server/client) |
| Messaging any program | Any program can message any other by id | Gap: a "who may message whom" permission is proposed | — |
| Terminal control sequences in program output (faking kernel messages or prompts, clearing the screen) | Program output, listed file names and file contents printed by `cat` pass printable ASCII, newline and tab only; other bytes become `?` (`console_write_untrusted`) | Protected | `user`, `fat32_test`, `shell` (CONTROL.TXT) |

## 3. Isolation and resources

| Attack | What Wyrm OS does | Status | Test |
|---|---|---|---|
| Reading or writing another program's memory | One address space per program (ARM ASIDs); other programs' pages are not mapped at all | Protected | `user` (twin, peek) on all boards |
| A crashing program taking the system down | Faults in a program end that program only | Protected | `user` (bad) |
| Exhausting memory or programs | At most 64 programs, 4 code pages and 1 stack page each | Partial: no memory quota per program yet | — |
| Hogging the CPU | Timer preemption every 20 ms | Partial: no priorities or quotas | `sched` |
| Kernel at a known address (helps every exploit) | The kernel is at a fixed address | Gap: kernel address randomisation (KASLR) | — |

## 4. Untrusted input from firmware, disks and devices

| Attack | What Wyrm OS does | Status | Test |
|---|---|---|---|
| Malformed firmware tables | Device tree, ACPI and UEFI memory map are checked: signatures, checksums, lengths (ACPI at most 1 MiB) and every entry inside its table; ACPI tables are mapped read-only; the one value read from ACPI byte code (`\_S5`) is found without running it, never past the table, and must fit its 3-bit field | Protected | `lib_test` (device tree), `aml_test`, every `pc` run |
| Malformed PCI configuration data | Buses are scanned at most once, a bridge may only lead to a later bus inside the MCFG range, and every loop has a fixed limit; configuration space is mapped one bus at a time, uncached and not executable | Protected | `pc-pci` |
| Hostile partition table | The GPT header and entry array must match their CRC-32s; sizes, positions and every partition are checked against the disk; partitions may not overlap or leave the usable area; any error rejects the whole table. A partition is a block device that cannot reach outside itself | Protected | `gpt_test`, `pc-image` |
| Hostile disk or file system | FAT32 checks every value against the volume; it detects cluster chains that loop or leave the volume, and program files are limited in size | Protected | `fat32_test`, `disk` |
| Device that never answers, or keeps the kernel busy | Waits on devices and loops driven by device data are bounded (keyboard, SD card, virtio, firmware mailbox, PC serial port) | Partial: the ARM serial port's transmit wait is not bounded | `keyboard`, `disk` |
| Device writing anywhere in memory with DMA | Drivers give a device only pages of their own: the AHCI driver hands each disk two pages (command structures and a bounce page) and copies data out, and the NVMe driver gives a controller five (its admin and I/O queues and a bounce page) and copies data out; a virtio disk on the PC gets its queue page and a bounce page, and data is copied out, and a virtio keyboard its one queue page (event buffers included); the xHCI USB controller gets its context table, two rings, the scratchpad pages it asks for, a bounce page, and three pages per device (five for a keyboard or mouse, six for a stick); caller buffers never go to the device. Bus mastering is turned on only for devices that have a driver | Partial: a malicious device can still ignore the addresses it was given. Gap: IOMMU (VT-d, AMD-Vi, Arm SMMU) | `pc-disk`, `pc-nvme`, `pc-usb`, `pc-virtio`, `pc-virtkbd` |
| Boot disk changed by the system | Nothing in Wyrm OS writes the boot disk: the disk driver is read-only | Protected | `pc-image` (the image must be unchanged after a boot) |
| Tampered boot image (loader or kernel replaced on the disk) | The loader checks the kernel's SLH-DSA-SHAKE-256s signature (`\WYRM\KERNEL.SIG`, context "Wyrm OS kernel") against the public key built into it, over the whole file and before parsing any of it; a changed, unsigned or otherwise-signed kernel is refused and the machine halts. The loader itself is not signed yet (Secure Boot must be off) | Kernel: protected. Loader: gap, Secure Boot signing (gap 6) | `pc` (signature checked on every boot), `pc-badsig`, `pc-nosig`, `pc-otherkey`, `slhsign_test` |
| Disk driver damaging the disk | The PC disk driver is read-only: the block layer and the driver both refuse writes | Protected | `pc-disk` (and every `pc` run checks the disk image is unchanged) |
| A program reading or misusing another program's keys | Keys stay in the kernel's key store; programs hold handles, each checked against its owner and the slot's generation; data is copied into the kernel, sealed there and copied back only on success; buffers must lie in the program's own writable memory; at most 8 keys per program and 1024 bytes per call; a program's keys are wiped when it ends | Protected | `keys_test`, `virt-user`, `pc-user` |
| Misbehaving disk controller | Answers are checked (disk signature, IDENTIFY data, sector size, the byte count of every transfer); every wait has a time limit; a port whose command fails is never used again | Protected | `pc-disk` |

## 5. CPU side channels and hardware

| Attack | What Wyrm OS does | Status |
|---|---|---|
| Spectre variant 1 (bounds check bypass) | Nothing yet | Gap: speculation barriers after checks on user-chosen indexes |
| Spectre variant 2 (branch target injection) | Nothing yet | Gap: IBRS/retpolines on x86, branch predictor invalidation on ARM |
| Meltdown (rogue data cache load) | Not needed on the Cortex-A72, which Arm lists as not affected | Gap for older Intel PCs: kernel page table isolation is needed before x86_64 user programs |
| Rowhammer | Nothing | Gap |

## 6. Boot chain and secrets

| Attack | What Wyrm OS does | Status |
|---|---|---|
| Replaced loader or kernel (bootkit) | The loader refuses a kernel without a valid SLH-DSA signature, then checks its ELF headers | Kernel: protected. Loader: gap, Secure Boot signing, and later measured boot (TPM) |
| Guessable secrets (stack canary) | The CPU's random instruction where it exists (RDRAND on x86_64, RNDR on Armv8.5) | Partial: the Cortex-A72 and older x86 CPUs fall back to the cycle counter, reported at boot as `counter (weak)` |
| Guessable keys (weak random numbers) | The kernel's random number generator (`kernel/random.c`): a 256-bit key turned into output by SHAKE256, replaced after every request so a later memory leak cannot reveal earlier outputs. Seeded at boot only from sources that cannot be predicted: RDSEED/RDRAND, RNDRRS/RNDR, and the boot loader's `/chosen/rng-seed`, which is wiped from the Device Tree after use. Keys are refused until 256 bits are credited, and the boot report says which | Protected on `virt` (device tree seed) and PCs with RDSEED or RDRAND. Gap: the Pi 4 under QEMU and CPUs without a random instruction have no strong source (keys refused); next, the Pi 4's hardware RNG | `random_test` (rules; output recomputed with hashlib); `lib_test` (`/chosen` lookup); the `Random:` line on every board |

## 7. Cryptography: post-quantum from the start

Wyrm OS has no encryption yet. When it gets some, it is post-quantum from the first
line. Progress is tracked in [ROADMAP.md](ROADMAP.md) ("Post-quantum cryptography"); SHA-3 and
SHAKE (FIPS 202, `lib/sha3.c`), which all three post-quantum standards are built on, are done, and so are the kernel random number generator (`kernel/random.c`) and ML-KEM-1024 key establishment (`lib/mlkem.c`, `lib/mlkem1024.c`, constant time, matching NIST's test vectors), and ML-DSA's building blocks (`lib/mldsa.c`: arithmetic, sampling, encoding) with ML-DSA-87 signatures (`lib/mldsa87.c`: key generation, signing and verification, matching NIST's test vectors; signatures are checked as untrusted input); SLH-DSA has its building blocks and SLH-DSA-SHAKE-256s signatures (`lib/slhdsa.c`: key generation, signing and verification, matching NIST's test vectors; signatures are checked as untrusted input); the PC loader checks the kernel with it (`KERNEL.SIG`, made by the build with a key kept outside the repository). Data an attacker records today could be decrypted once large quantum computers exist
("harvest now, decrypt later"), and the RSA and elliptic-curve algorithms in use today would
fall to them. So Wyrm OS uses NIST's post-quantum standards (published August 2024) wherever
public-key cryptography is needed:

| Use | Algorithm | Notes |
|---|---|---|
| Key establishment (network connections, wrapping disk and file keys, sharing keys between devices) | ML-KEM-1024 (FIPS 203) | Hybrid with X25519 while the new schemes are young: the shared secret combines both, so it holds as long as either does |
| Signatures (program and update signing, signed packages) | ML-DSA-87 (FIPS 204) | |
| Boot chain (our loader checking the kernel) | SLH-DSA (FIPS 205), SHAKE-256 parameter sets | Hash-based: its security rests only on the hash function, the most conservative choice for the root of trust. Larger signatures do not matter at boot |
| Encryption of data (disks, files, network traffic) | ChaCha20-Poly1305 (RFC 8439, `lib/chacha20poly1305.c`, done); AES-256-GCM only with the CPU's AES instructions; AES-256-XTS for whole disks | Symmetric ciphers stay safe with 256-bit keys (Grover's algorithm halves the effective key length, leaving 128 bits). No 128-bit keys. ChaCha20 first: only additions, rotations and XORs, so it is constant time in software on every board, where table-based AES is not |
| Hashing and key derivation | SHA-384, SHA-512, SHA3-256 or SHAKE-256; HKDF with them | No SHA-1 or MD5 |

**No RSA, anywhere.** Wyrm OS's own code never uses RSA, for encryption, key exchange or
signatures, and never relies on an RSA check for its security. Classical elliptic-curve
cryptography appears only inside a hybrid (X25519 next to ML-KEM), never alone: if it is ever
broken, ML-KEM still protects the key.

Rules for the implementation:
- **Written from the standards.** Code follows the FIPS documents directly, under the from-scratch
  rule (CONTRIBUTING.md §1), and every algorithm must pass NIST's published test vectors before
  anything uses it.
- **Constant time.** No branch or memory index may depend on a secret, so timing and cache
  side channels cannot reveal keys.
- **Keys stay in the kernel.** Programs ask the kernel's crypto service to use a key; they never
  see the key. Keys are wiped from memory when they are no longer needed.
- **Strong randomness first.** Keys need a strong random source on every board (gap 1 below).
  Nothing generates keys from the cycle counter.
- **UEFI Secure Boot is not trusted alone.** It is the PC firmware's own check, and it uses RSA,
  which Wyrm OS does not rely on. Secure Boot may stay on as an extra first link (many PCs need
  it), but what counts is our loader checking the kernel with SLH-DSA.

## Gaps, in suggested order

1. Strong boot entropy on the Pi 4 (its hardware RNG); the kernel random number generator
   and the device tree seed are done.
2. Guard pages below thread stacks.
3. A "who may message whom" IPC permission.
4. Copy-in of system call data, before SMP.
5. Kernel page table isolation and Spectre mitigations, before x86_64 user programs.
6. Secure Boot signing for the PC image's loader (the loader already checks the kernel's
   SLH-DSA signature, §7), and a decision on where the release signing key is kept.
7. IOMMU, before drivers that use DMA on real hardware.
8. KASLR, memory quotas per program.
9. The post-quantum crypto service (§7): the kernel's key store and its system calls are
   done (ChaCha20-Poly1305 with keys that never leave the kernel); ML-KEM and ML-DSA
   operations through it follow, before disk encryption, signed programs or networking.
