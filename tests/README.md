<!--
  Project: Wyrm OS
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# `tests/`

`make test` runs every `tests/*.sh`. All tests run headless and need only the cross toolchain,
QEMU and a host C compiler. CI runs the same command.

## Host unit tests: `lib_test.sh`

Builds `lib/` and the page allocator for the development machine and checks `memset`, `memcpy`,
`strlen`, CRC-32 (the standard check value, and the same value computed in pieces), the `kprintf` formatter (every conversion, width, padding, 64-bit limits), hypervisor names from CPUID signatures (known ones named, a changed or unknown one not, unprintable bytes replaced, trailing padding dropped), the Device
Tree reader against `fdt_test.dts` (64-bit cells, several memory nodes and ranges, nested `reg`
properties, `/memreserve/` entries, a damaged header), `kernel/pmm.c` and `kernel/heap.c` on fake RAM (two ranges
with a gap, unaligned and out-of-range reservations, every page handed out exactly once,
contiguous runs, refused bad frees).

## FAT32 tests: `fat32_test.sh`

Builds `fs/fat32.c` for the development machine and tests it on a FAT32 volume made by
`mkfat32` from `tests/disk/`, held in memory behind a fake block device with spare sectors after
the volume. Every file is found (in any letter case) and read in pieces of every length from 1 to
1025 bytes. Bad 8.3 names and missing files are not found. Damaged boot sectors (signature,
sector size, cluster size, FAT count, FAT12/16 fields, sizes, root cluster) are refused. A
cluster chain that ends early or points at a free, reserved, bad or out-of-volume cluster makes
the read fail. A looping root directory ends the lookup within one step per cluster. A failing
disk makes every call fail.

## GPT tests: `gpt_test.sh`

Builds the GPT reader (`kernel/gpt.c`) for the development machine and tests it on a disk image
made by `tools/mkdisk.c`. The EFI system partition must be found at its place, read as a block
device of its own that refuses reads past its end and writes, and mounted through FAT32. A
damaged primary header, a header at the wrong position or a damaged primary entry array must
make the reader use the backup table; damage to both copies, a blank disk and 4096-byte sectors
must be rejected. Hostile tables, whose checksums are recomputed around bad values, must be
rejected as a whole: a partition past the usable area or ending before it starts, overlapping
partitions, 4 billion entries, an entry array inside the usable area, a header larger than a
sector and 64-byte entries.

## VHD tests: `vhd_test.sh`

Builds the VHD maker (`tools/mkvhd.c`) and checks its output on three images (64 MiB, one
sector, 10 MiB) against Microsoft's Virtual Hard Disk Image Format Specification 1.0: the
sectors must be copied unchanged, and every footer field (cookie, version, sizes, disk type,
reserved bytes, UUID version) and the checksum must be right, the CHS geometry equal to values
worked out by hand from the specification's appendix. An image that is not whole sectors and a
missing image must be refused; the same image must give the same VHD, and different images
different unique IDs. The `pc-vhd` boot run boots the PC from the VHD.

## Random number generator tests: `random_test.sh`

Builds the kernel's random number generator (`kernel/random.c`) with SHA-3 for the development
machine. Key requests must be refused, with the buffer zeroed, until 256 bits of entropy are
credited, and allowed from then on; a source is credited at most 8 bits per byte; two requests
never give the same output; input with no credit must still change the output. The outputs for
fixed inputs are then recomputed from the construction described in `kernel/random.c` with
Python's hashlib, an independent SHAKE256, which also checks that the key is replaced after
every request.

## ML-KEM tests: `mlkem_test.sh`

Builds the ML-KEM building blocks (`lib/mlkem.c`) with SHA-3 for the development machine. The
reduction mod q is checked for every input below 2^24; Compress and Decompress for every input
and every width against exact rounding and against FIPS 203's error bound. NTT round trips, NTT
multiplication against schoolbook multiplication mod X^256 + 1, byte encoding round trips (with
ByteDecode_12 reducing mod q) and sampled coefficients below q are checked in C; sampling
(SampleNTT, SamplePolyCBD with PRF) and the NTT are then compared with a second implementation
of the same FIPS 203 algorithms in Python. ML-KEM-1024 must reproduce 28 cases from NIST's
ACVP test files (`tests/vectors/mlkem1024.txt`): key generation, encapsulation, decapsulation
of valid and modified ciphertexts (implicit rejection), and both key checks, where a rejected
key must also make the operation fail. A key pair made by the test must agree on the secret,
and a changed ciphertext must not give it.

## SLH-DSA tests: `slhdsa_test.sh`

Builds the SLH-DSA building blocks (`lib/slhdsa.c`, FIPS 205, SLH-DSA-SHAKE-256s) for the
development machine. The address layout is checked byte by byte (and that setting the type
clears exactly the last three words), base_2b with 4-, 6- and 12-bit digits, and chains (3 then
4 steps equal 7; 0 steps change nothing; the step position matters). The WOTS+ public key
computed back from a signature must equal the generated key, and a changed message, signature
byte, key pair address or public seed must give a different key. Then PRF, F, H, a chain, a
WOTS+ public key and a WOTS+ signature are compared with a Python implementation of the same
FIPS 205 algorithms (hashlib's SHAKE-256). The hypertree: a signature must verify against the top
tree's root, and another leaf, tree, message or root (one differing only in its last byte), and
a changed byte in each of the 8 layers, must be rejected. The Python side also rebuilds an XMSS
tree and the top tree, compares the XMSS root and signature, and verifies the C hypertree
signature with its own implementation of Algorithm 13.

## SLH-DSA-SHAKE-256s tests: `slhdsa256s_test.sh`

Runs SLH-DSA (`lib/slhdsa.c`) against NIST's ACVP test vectors for FIPS 205
(`tests/vectors/slhdsa256s.txt`, taken unchanged from the ACVP server's files; the header names
the vector set and test groups). Key generation from NIST's seeds, and deterministic and hedged
signing (pure with a context, and internal), must give NIST's keys and signatures byte for byte.
NIST's verification cases must come out as NIST says: valid signatures accepted; a changed
message, R, FORS part or hypertree part, and signatures one byte too short or too long,
rejected. Our own signatures must verify, not with another context or message, and a context
of 256 bytes must be refused.

## ChaCha20-Poly1305 tests: `chacha20poly1305_test.sh`

Runs ChaCha20-Poly1305 (`lib/chacha20poly1305.c`) against all 24 test vectors of RFC 8439
(`tests/vectors/rfc8439.txt`, copied unchanged from the RFC): keystream blocks, encryption,
Poly1305 tags (including the appendix's carry and reduction edge cases, and every vector fed
in two pieces split at every point and byte by byte), Poly1305 key generation, and the AEAD
both ways and in place. A changed ciphertext byte, tag bit, additional data, nonce or key and a
shortened message must be refused with the output untouched; the 32-bit block counter must
never wrap. Then 300 random messages (0-1100 bytes, random additional data, keys and nonces)
must seal exactly as the Python `cryptography` package (OpenSSL) seals them.

## AML tests: `aml_test.sh`

Builds the AML reader (`lib/aml.c`) for the host. The `\_S5` sleep type values must be found
in the usual encodings, and AML that is cut short, not a Name definition or holds values
outside SLP_TYP refused. Two virtio devices written as QEMU's virt machine writes them must
give their registers (0x0a000000, 0x0a000200, 0x200 bytes) and interrupts (48, 49); every
copy cut short must give none, and never be read past. A descriptor running past its
buffer, a `_CRS` without registers, another `_HID` and a `_HID` that only starts the same
must be skipped, and a device's `_CRS` must never be taken from the next device.

## ACPI table tests: `acpi_test.sh`

Builds the ACPI table reader (`lib/acpi.c`) for the host with tables made in memory. Good ACPI
2.0 tables must be found by signature and minimum length. A table with a bad checksum, one
shorter than its own header or longer than the limit, address 0 and an address range that
wraps must be refused. So must a root pointer with a bad signature, checksum, extended
checksum or extended length, and a root table with a bad checksum or the wrong signature.
Memory the mapping function refuses must not be read, and an ACPI 1.0 root pointer must lead
to the RSDT at its 32-bit address. The SPCR must give QEMU virt's PL011 (0x09000000, GIC
interrupt 33), and no interrupt when it is not a GIC one; the MADT must give the GICv2
distributor, the first enabled CPU interface (a disabled one is skipped) and the number of
enabled CPUs, and a GICv3 redistributor range; the GTDT must give the non-secure EL1 timer's
interrupt (30), its flags and the virtual timer's (27). A structure running past the end of the MADT
or with length 0 must end the walk, and tables too short must be refused.

## Key store tests: `keys_test.sh`

Builds the kernel's key store (`kernel/keys.c`) for the host with the real random generator
and ChaCha20-Poly1305. No key may be made before the generator is strong. Keys must differ and
their handles must never be 0. Sealed data must open again only for its owner, with the same
key and additional data; another program's handle, handle 0, made-up handles, a destroyed
key's handle and an old handle to a reused slot must be refused, and a changed message or
nonce rejected, with the output untouched. Nonces must count up from 0, so the same data seals
differently. A full store refuses more keys. Destroying a key and ending its owner must wipe
its memory, and only that owner's keys. A sealed message must open with ChaCha20-Poly1305
itself, as `include/keys.h` describes its layout.

## Signing tool tests: `slhsign_test.sh`

Builds the boot chain's signing tool (`tools/slhsign.c`) and checks it: key pairs of 64 and 128
bytes, the secret key readable by its owner only and never overwritten, two key pairs
different; signatures of 29,792 bytes, the same for the same file, and valid; a changed file, a
changed signature, signatures one byte short or long, and another key's public key rejected.
The public key written as C source (`pubkey-c`) must hold the key's 64 bytes in order and
compile; a key of the wrong size is refused.

## ML-DSA tests: `mldsa_test.sh`

Builds the ML-DSA arithmetic (`lib/mldsa.c`) for the development machine. Power2Round and
Decompose (with both gamma2 values of FIPS 204), HighBits and LowBits are checked for every value
below q against versions written straight from Algorithms 35 and 36, including their output
ranges; UseHint(MakeHint(z, r), r) must equal HighBits(r + z) for random r and small z. The
reduction mod q is checked on edge cases and a million random products; NTT round trips,
multiplication in NTT form against schoolbook multiplication mod X^256 + 1. Bit packing must
round-trip for every range ML-DSA uses; the norm bound check must pass a coefficient of
magnitude bound - 1 and fail one of magnitude bound, positive or negative; hint packing must give the layout of Algorithm 20 on a
known set, and each malformed hint encoding (non-zero padding, a decreasing count, a repeated or
decreasing position, a count past omega) must be rejected on its own. The NTT, the samplers
(RejNTTPoly, RejBoundedPoly, ExpandMask, SampleInBall) and BitPack are compared with a Python
implementation of the same FIPS 204 algorithms.

## ML-DSA-87 tests: `mldsa87_test.sh`

Builds ML-DSA-87 (`lib/mldsa87.c` with `lib/mldsa.c` and SHA-3) for the development machine.
Key generation must give exactly the public and private keys of 10 cases from NIST's ACVP test
files (`tests/vectors/mldsa87.txt`), and signing exactly the signatures of 10 more
(deterministic, hedged, and Sign_internal). The private key's s1 and s2 must lie in [-2, 2], and
seeds differing in one bit must give different keys. Signatures made here must have z within
gamma1 - beta and a valid hint encoding; the same random value must give the same signature and
another one a different signature; a context string of 255 bytes is accepted and one of 256
refused. Verification must give NIST's verdict on 13 more cases (valid signatures, and modified
messages, c~, z and hints). A signature made here must verify, and must not verify after any
change: the message, the context, the key, one bit anywhere in the signature, a z coefficient at
gamma1 - beta, non-zero hint padding or a hint count past omega. A signature of (no context,
256 bytes || message) must not verify as (256-byte context, message), and 300 signatures of
different messages must all verify.

## Font and console tests: `fbcon_test.sh`

Builds the font (`lib/font.c`) and the text console (`kernel/fbcon.c`) for the development
machine and tests them on a framebuffer in memory: every printable glyph has pixels and differs
from every other, capitals and digits stay above the descender row, characters without a glyph
show as a box; text lands in the right cells pixel for pixel, a full line wraps only when the
next character comes, carriage return, tab and backspace move the cursor, the text scrolls past
the last line, and nothing is drawn outside the cells. `fbcon_test render` draws the reference
screens the boot tests compare with.

## Boot tests: `boot_test.sh`

Each run builds a kernel, boots it in QEMU and checks the serial console. Every run must print
the banner, the board name, `EL: 1`, the RAM found in the Device Tree, the page count, `MMU: on` and the timer line. Kernels
boot as raw images, so QEMU passes the Device Tree in x0: its own for `virt`, and the one built
from `board/rpi4/qemu.dts` for the Pi (QEMU fills in the memory node). Self-test kernels are built with
`make KERNEL_TEST=<name>` (see `kernel/selftest.c`) into `build/<board>-test-<name>/`.

| Run | What it proves |
|---|---|
| `virt`, `rpi4` | Normal boot on both boards; console, GIC and timer come up; every run must find the 64 MiB FAT32 test disk (virtio on `virt`, SD card on `rpi4`) and mount its volume; the normal `virt`, `virt-el2` and `rpi4` kernels then load `HELLO.BIN` from the disk and run it |
| `virt`, `virt-el2`, `rpi4` (screen) | The kernel sets up the screen (QEMU's `ramfb` through `fw_cfg` on `virt`, the firmware framebuffer through the mailbox on `rpi4`) and shows its boot messages there; a screen dump taken through QMP (`tests/screen_check.py`) must be 1024x768, its first three text lines (empty, banner, board) must match the host's rendering by `fbcon_test` pixel for pixel, and the strip below the last line must be the background color |
| `virt-gic3`, `virt-irqgic3` | GICv3 (Phase 9): on a `gic-version=3` machine, `virt-gic3` (entered at EL2) must report the GICv3 (distributor 0x08000000, this core's redistributor 0x080a0000) and boot as the plain run does, up to the shell; `virt-irqgic3` must pass the interrupt self-test on the GICv3 |
| `virt-uefigic3` | As `virt-uefi` on a GICv3 machine: the kernel must take the GICv3 from the MADT (redistributors at 0x080a0000) |
| `virt-uefi`, `virt-uefidt`, `virt-uefibad` | AArch64 UEFI (Phase 9): edk2 firmware must start our AArch64 loader (`BOOTAA64.EFI`) from an EFI system partition folder; the loader must report itself, UEFI 2.x and the firmware, 900-1024 MiB free in the firmware's memory map, and the ACPI tables (`virt-uefi`) or, with ACPI off, the device tree the firmware hands over (`virt-uefidt`), then check the kernel's signature and load the kernel at 0x40080000. `virt-uefi` (ACPI only) must then start the kernel without a device tree: the kernel must take its RAM from the UEFI memory map, check and list the ACPI tables (FACP, APIC, GTDT and SPCR among them), take its serial port from the SPCR (the PL011 at 0x09000000, GSI 33), its GICv2 from the MADT (distributor 0x08000000, CPU interface 0x08010000, 1 CPU) and its timer's interrupt from the GTDT (GSI 30, level, active high), find its virtio disk and keyboard in the DSDT (32 slots, 2 in use), draw on the UEFI screen, start HELLO.BIN from that disk and reach the shell; `virt-uefidt` must leave the firmware and start the kernel with the device tree, at the same address the kernel reports on its `DTB:` line, and the kernel must boot as in the plain `virt` run, up to the shell. Its page allocator must take its RAM from the UEFI memory map the loader hands over (900 MiB or more free) and keep the firmware's memory (more than 0 KiB). Both loader runs must report the firmware's screen (edk2's 800x600 ramfb mode); both kernels must draw on that screen, and the boot messages must be on it pixel for pixel, as in the plain runs. Both must keep memory for the firmware and have 900 MiB or more free. `virt-uefibad`: one bit of the kernel changed must be refused before it is loaded |
| `pc` | x86_64 PC (QEMU `q35`): OVMF UEFI firmware must start our loader from the EFI system partition folder; the loader must report itself and the firmware, load the kernel at 2 MiB, leave the firmware and start it; the kernel must report its range, 900-1024 MiB of usable RAM (of QEMU's 1 GiB) and the screen from UEFI, all on COM1. The PC is emulated, so it gets `PC_BOOT_TIMEOUT` (40 s) |
| `virt-el2` | `virt` with virtualization: entered at EL2, the kernel drops to EL1 (the Pi is always entered at EL2) |
| `virt-fault`, `rpi4-fault` | A breakpoint reaches the exception vectors and is reported (EC `0x3c`) |
| `virt-abort`, `rpi4-abort` | With the MMU on, a load from an unmapped address is reported as a data abort, level 1 translation fault, with FAR = that address |
| `virt-irq`, `rpi4-irq` | A software interrupt goes through the GIC, IRQ vector and dispatch and returns; an interrupt with no handler is reported once and disabled |
| `virt-timer`, `rpi4-timer` | 50 timer ticks take 500 ms (within 10%) by the hardware counter |
| `virt-rodata`, `rpi4-rodata` | Writing a kernel constant is a permission fault, with FAR = that address |
| `virt-nx`, `rpi4-nx` | Jumping into kernel data is an instruction abort (permission fault): data never runs as code |
| `virt-null`, `rpi4-null` | Reading address 0 is a translation fault (on the Pi, page 0 is RAM and deliberately unmapped) |
| `virt-thread`, `rpi4-thread` | Three kernel threads take turns in order, keep their values across switches, and their stacks are freed when they exit |
| `virt-sched`, `rpi4-sched` | Three threads that never yield all get regular turns from the timer (round-robin, 20 ms slices), then stop and are freed |
| `virt-disk`, `rpi4-disk` | The test disk's FAT32 boot sector (OEM name, 0x55 0xaa signature) is read from sector 0 (virtio disk on `virt`, SD card on `rpi4`); three sectors written at the end of the disk read back the same and are found at the end of the disk image file on the host; out-of-range and empty requests are refused; the FAT32 volume is mounted and `HELLO.TXT` and `NOTES.TXT` read back with the sizes and Adler-32 checksums of the files in `tests/disk/`; the program `HELLO.BIN` is loaded from the disk and run twice, printing with the console permission and refused printing without it, exiting with its argument plus one; nothing leaks |
| `virt-user`, `rpi4-user` | User programs run at EL0 and use system calls; a bad pointer and an unknown call are refused; programs that write their own code or read kernel memory are killed while the kernel keeps running; two copies of one program at the same addresses keep separate memory; a program that gave up the console permission is refused printing and cannot get it back; a server answers two clients by message and a send to a program that ends without receiving fails; no pages or page tables leak |
| `virt-shell` | The normal kernel reaches the shell; `version`, `ls`, `cat HELLO.TXT`, `run HELLO.BIN 41`, `echo Hi theX` + Backspace + `re`, and an unknown command are typed through QMP and each answer is checked (the listing with sizes, the file text, exit code 42, `Hi there`, the error message) |
| `virt-keyboard` | Once the kernel prints that it is ready, `tests/send_keys.py` types `Hello, Wyrm OS! a+b=(c) "ok"? [x]_y` and Enter on QEMU's virtio keyboard through QMP; the kernel must read back exactly that line (so every key went through the driver's interrupt, the key map and Shift) and drop nothing |
| `virt-heap`, `rpi4-heap` | 512 objects of every size class and multi-page sizes never overlap, are reused after `kfree`, and bad frees are refused |
| `virt-pmm`, `rpi4-pmm` | Every free page is handed out once, written and returned, none inside the kernel; a double or misaligned free is refused; a 16-page run works |

Run a subset with `RUNS="virt-irq rpi4-irq" sh tests/boot_test.sh`. Console logs are kept in
`build/test/`.
