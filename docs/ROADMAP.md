<!--
  Project: Wyrm OS
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# Wyrm OS — Roadmap

Work moves top to bottom. Each `[ ]` item is one small, testable step.
When a whole phase is done, builds cleanly and passes its tests, it is merged
from `dev` into `main` and released with the version shown.

Coarse items (later phases) are split into small steps before work on them starts.

## Phase 1 — First boot (v0.1.0)
- [x] Folder structure (`arch/`, `board/`, `kernel/`, `drivers/`, `lib/`, `include/`, `tests/`) and Makefile following CONTRIBUTING.md §4: out-of-tree `build/<board>/`, `BOARD`, `CROSS_COMPILE`, `V=1`, `-MMD -MP`, `-Werror`, targets `all run debug test format check-format clean distclean help`
- [x] `include/types.h`, `include/compiler.h`, `include/mmio.h` (fixed-width types, attributes, MMIO helpers)
- [x] Linker scripts: `virt` (load at 0x40080000) and `rpi4` (load at 0x80000)
- [x] `arch/aarch64/boot.S`: park secondary cores, set up the stack, zero BSS, call `kernel_main`
- [x] HAL interface `include/hal.h`: `hal_init`, `hal_console_putc`, `hal_console_getc`
- [x] PL011 UART driver; `board/virt` (UART at 0x09000000) and `board/rpi4` (UART at 0xFE201000)
- [x] `lib/`: `memset`, `memcpy`, `strlen`, `kprintf` (%s %c %d %u %x %p)
- [x] `kernel_main` prints the Wyrm OS banner; boots in QEMU on both boards
- [x] `tests/boot_test.sh` + `make test`: boots each board in QEMU headless and checks the banner appears
- [x] GitHub Actions CI (`.github/workflows/ci.yml`): on Ubuntu with `aarch64-linux-gnu-gcc` + `qemu-system-aarch64`, run `make check-format`, build both boards, `make test`

## Phase 2 — Exceptions and time (v0.2.0)
- [x] Drop from EL2 to EL1 at boot
- [x] Exception vector table; print ESR/ELR/FAR on any unexpected exception
- [x] Interrupt controller: GIC on `virt`, GIC-400 on `rpi4`, behind the HAL
- [x] ARM generic timer interrupt (100 Hz tick) and uptime counter
- [x] Tests for each of the above in `tests/`

## Phase 3 — Memory (v0.3.0)
- [x] Read RAM size from the Device Tree passed by firmware / QEMU
- [x] Physical page allocator (4 KB pages)
- [x] MMU on: identity-mapped page tables for RAM (cached) and devices, caches enabled
- [x] Kernel mapped with least privilege: code read-only, data never executable, page 0 unmapped
- [x] Kernel heap: `kmalloc` / `kfree`

## Phase 4 — Processes and permissions (v0.4.0)
- [x] Kernel threads and context switch
- [x] Round-robin scheduler driven by the timer
- [x] User mode (EL0) and system calls: programs in their own pages, `write` / `yield` / `exit`, a faulting program is killed, not the kernel
- [x] Per-process address spaces: each process gets its own page tables
- [x] Per-process permission table checked by the kernel (privacy pillar)
- [x] Message-passing IPC between processes

## Phase 5 — Storage (v0.5.0)
- [x] virtio devices found through the Device Tree; the block device identified, its size read and features negotiated (`virt`)
- [x] virtio-blk: read and write sectors through a virtqueue (`virt`)
- [x] SD card found: host controller reset, card identified and its size read (`rpi4`)
- [x] SD card: read and write blocks, registered as a block device (`rpi4`)
- [x] FAT32 test disk built by our own host tool (`tests/mkfat32.c`)
- [x] FAT32 read support: mount the disk, find a file in the root directory, read it
- [x] Load a program from disk and run it

## Phase 6 — Screen and input (v0.6.0)
- [x] Framebuffer on `virt`: QEMU `ramfb` set up through `fw_cfg`; checked from a screen dump
- [x] Framebuffer on `rpi4`: mailbox framebuffer from the VideoCore firmware
- [x] Bitmap font and on-screen text console
- [x] Keyboard input (virtio-input on `virt`; USB later)
- [x] Simple shell

## Phase 7 — x86_64 PCs (v0.7.0)
First target: a PC virtual machine in VMware Workstation, then a real laptop (ASUS ROG
Zephyrus) booted from a USB stick. Development and tests use QEMU's `q35` PC with UEFI
firmware (OVMF). No legacy BIOS.
- [x] `pc` board and x86_64 toolchain (clang + lld): our own UEFI loader (`BOOTX64.EFI`) started by OVMF in QEMU `q35` reports itself, the firmware and the memory map on COM1
- [x] The loader loads the x86_64 kernel, leaves the firmware (memory map and screen handed over) and the kernel prints on the serial port
- [x] CPU setup: GDT, IDT, exceptions reported like on AArch64
- [x] Memory: UEFI memory map into the page allocator (firmware page tables and read-only mapped pages kept until the kernel has its own)
- [x] Page tables: the kernel's own, with the kernel mapped least-privilege (as on AArch64)
- [x] Interrupts and timer: local APIC and its timer behind the HAL, with the portable interrupt, tick and thread code built for x86_64
- [x] Device interrupts: I/O APIC, found through the ACPI tables (MADT)
- [x] Screen: UEFI GOP framebuffer with the on-screen text console from Phase 6
- [x] Keyboard: PS/2 (i8042) keyboard, as VMware and most laptop firmware provide
- [x] PCI: devices found through the ACPI MCFG table (PCI Express configuration space), following bridges
- [x] Disk: AHCI (SATA) driver as a block device, so FAT32 files load on x86_64 (read-only for now)
- [x] User mode on x86_64: ring 3, system calls (SYSCALL), protections, with built-in test programs
- [x] Programs loaded from FAT32 on x86_64 (HELLO.BIN built for x86_64 and started at boot)
- [x] Shell on x86_64 (the Phase 6 shell on the PC keyboard and screen, with `run`)
- [x] Bootable image (`make BOARD=pc image`): a GPT disk with an EFI system partition for USB sticks, and a `.vmdk` for VMware Workstation (Secure Boot off)
- [x] GPT partitions: the kernel finds FAT32 volumes inside partitions, so the shell sees the boot disk's files
- [ ] Checked on VMware Workstation and on the ASUS ROG Zephyrus laptop

## Post-quantum cryptography, part 1 (alongside the phases)
Policy in [SECURITY.md](SECURITY.md) §7: no RSA; NIST's post-quantum standards; every
algorithm written from its standard and checked against independent test vectors.
- [x] SHA-3 and SHAKE (FIPS 202): Keccak-f[1600], the base of ML-KEM, ML-DSA and SLH-DSA
- [x] Kernel random number generator (SHAKE256, key replaced after every request), seeded only from strong sources: RDSEED/RDRAND, RNDRRS/RNDR and the device tree seed; keys refused until 256 bits
- [ ] Pi 4 hardware RNG as a seed source, so the Pi 4 can make keys
  Note: blocked. Broadcom publishes no register manual for the BCM2711 RNG (RNG200); the only descriptions are in other projects' source code, which CONTRIBUTING.md §1 rules out. Needs the owner's decision (a manual, or another seed source such as the firmware's device tree seed).
- [x] ML-KEM building blocks (FIPS 203): NTT, multiplication in NTT form, compression, byte encoding, sampling (SampleNTT, SamplePolyCBD), constant time
- [x] ML-KEM-1024 key establishment (FIPS 203): key generation, encapsulation and decapsulation, checked against NIST's test vectors
- [x] ML-DSA arithmetic (FIPS 204): NTT mod q = 8380417, Power2Round, Decompose and hints, constant time
- [x] ML-DSA sampling and encoding: ExpandA, ExpandS, ExpandMask, SampleInBall, bit packing of keys and signatures
- [x] ML-DSA-87 key generation (FIPS 204, Algorithm 6), checked against NIST's test vectors
- [x] ML-DSA-87 signing (Algorithm 7, hedged with fresh randomness), checked against NIST's test vectors
- [x] ML-DSA-87 verification (Algorithm 8): NIST's valid and invalid signatures, and every malformed input rejected

## Phase 8 — Most PCs and virtual machines (v0.8.0)
Goal: the `pc` image boots on most x86_64 PCs and PC virtual machines, not only the first test
laptop. Only standard, publicly specified hardware interfaces are covered (chips that need a
driver per vendor, such as Wi-Fi and graphics cards, come later). Every driver treats its
device's replies as untrusted input.
- [x] NVMe controller (NVM Express Base Specification 2.0): reset, admin queues, Identify of the controller and its first namespace (model, size, block size)
- [x] NVMe reads: an I/O queue pair and a read-only block device, so the PC reads FAT32 from its own SSD
- [x] USB host controller: xHCI (eXtensible Host Controller Interface 1.2) taken from the firmware, reset and started, with its command and event rings; ports read
- [x] USB devices: slots, addresses and device descriptors of the devices on the ports (enumeration)
- [x] USB keyboard (USB HID 1.11, boot protocol), for PCs without PS/2 emulation
- [x] USB mouse (HID boot protocol) and a pointer input layer for the kernel
- [x] USB sticks, part 1: mass storage interface, bulk endpoints, Bulk-Only Transport, and the stick identified with SCSI commands (INQUIRY, TEST UNIT READY, READ CAPACITY)
- [x] USB sticks, part 2: reads (SCSI READ (10)) as a read-only block device, so files on the boot stick can be read
- [x] Boot volume: the loader tells the kernel which disk and partition it was loaded from, and programs and the shell use that volume (on a PC with Windows, the SSD's own EFI partition is found first)
- [x] virtio over PCI on the PC, part 1 (Virtio 1.2, 4.1): the modern PCI transport and virtio disks, for QEMU/KVM, Proxmox and similar hosts
- [x] virtio over PCI, part 2: the virtio keyboard (virtio-input over PCI)
- [x] Power: shut down and restart through ACPI (`poweroff` and `reboot` in the shell)
- [x] Device report: the boot report lists the PCI devices found and which have a driver, so testers can report missing hardware
- [x] VirtualBox: boot image and a checklist in `board/pc/README.md`
- [x] Hypervisor in the boot report: `VM:` names the hypervisor from its CPUID signature (Hyper-V, KVM, VMware, VirtualBox, QEMU, Xen, ...) or says none is reported, so test reports say where they ran
- [ ] Hyper-V Generation 2, part 1: hypercall page and SynIC, and the VMBus connection (version negotiation, channel offers listed in the boot report), from Microsoft's Hyper-V Top Level Functional Specification
- [ ] Hyper-V Generation 2, part 2: synthetic SCSI disk (storvsc) over VMBus, read-only
- [ ] Hyper-V Generation 2, part 3: synthetic keyboard over VMBus
  - Note: QEMU on macOS has no Hyper-V emulation (VMBus needs KVM's), so these parts need a Linux CI job with KVM or checks on a real Hyper-V host. Waiting for the owner's decision on how to test them; work continues with the next independent items meanwhile
- [ ] Tested hardware list in docs/HARDWARE.md, checked on VMware, VirtualBox, QEMU/KVM, Hyper-V and real PCs

## Post-quantum cryptography, part 2
- [x] SLH-DSA, part 1 (FIPS 205, SLH-DSA-SHAKE-256s): addresses, the SHAKE hash functions and the WOTS+ one-time signature
- [x] SLH-DSA, part 2: XMSS trees and the hypertree (Algorithms 9-13)
- [x] SLH-DSA, part 3: FORS, key generation, signing and verification (Algorithms 14-24), checked against NIST's test vectors
- [x] SLH-DSA, part 4a: the host signing tool (`tools/slhsign.c`): key pairs, deterministic signatures of the kernel, verification
- [x] SLH-DSA, part 4b: the build signs the kernel (`KERNEL.SIG`) with a key kept outside the repository, and the loader checks the signature with its built-in public key before starting the kernel; boot runs with a changed kernel and a missing signature
  - Note: the owner decides where the release signing key is kept (the build uses a local development key, never committed)
- [x] Authenticated encryption, part 1: ChaCha20-Poly1305 (RFC 8439), constant time, checked against the RFC's test vectors and an independent implementation. Chosen over AES-256-GCM because it is constant time in plain software on every board; AES without hardware instructions needs table lookups that leak timing
- [x] Authenticated encryption, part 2a: the kernel's key store (`kernel/keys.c`): 256-bit keys from the strong random generator, named by handles, owned by one program each, never readable; sealing and opening with ChaCha20-Poly1305, with nonces the store counts itself; keys wiped when destroyed or when their owner ends
- [x] Authenticated encryption, part 2b: system calls for the key store (new key, seal, open, destroy), keys released when a program ends, and a user-mode self-test; AES-256 with the CPUs' AES instructions can join later

## Phase 9 — ARM PCs and Apple Silicon virtual machines (v0.9.0)
Goal: Wyrm OS boots on 64-bit ARM machines with UEFI firmware, as ARM PCs and the virtual
machines on Apple Silicon Macs have, finding its hardware through ACPI.
- [x] UEFI on AArch64, part 1: the AArch64 loader (`BOOTAA64.EFI`, clang and lld-link) reports itself, the firmware, its free memory and the ACPI and device tree tables the firmware hands over; boot runs on QEMU `virt` with edk2 firmware
- [x] UEFI on AArch64, part 2: the loader shares its file reading, signature check and ELF loading with the PC loader, and loads and checks the AArch64 kernel (`KERNEL.ELF` and `KERNEL.SIG`)
- [x] UEFI on AArch64, part 3a: with a device tree from the firmware, the loader leaves the firmware (`ExitBootServices`), turns the MMU and caches off and starts the kernel with that device tree; the kernel boots as from QEMU directly, up to the shell
- [x] UEFI on AArch64, part 3b: the loader also hands over the UEFI memory map (`struct boot_info`, shared with the PC); the kernel's page allocator takes its RAM from it, keeping the firmware's runtime regions
- [x] UEFI on AArch64, part 3c: the loader also hands over the screen (GOP) and the ACPI root pointer; the kernel draws on the firmware's screen, as an ARM PC has no other
- [x] UEFI on AArch64, part 4a: with ACPI only (no device tree), the loader starts the kernel anyway; the kernel takes its RAM from the UEFI memory map and checks and lists the ACPI tables, with the table reader shared with the PC (`lib/acpi.c`, host-tested)
- [x] UEFI on AArch64, part 4b: the serial port from the SPCR and the GICv2 from the MADT, instead of the board's fixed addresses (only inside the board's device window)
- [x] UEFI on AArch64, part 4c: a GICv3 driver (distributor, redistributors, the system-register CPU interface), as ARM laptops have, chosen by the distributor's ID and checked against the MADT; boot runs with `gic-version=3`
- [x] UEFI on AArch64, part 4d: the timer's interrupt from the GTDT, and a boot check that the first tick arrives
- [x] UEFI on AArch64, part 4e: the virtio-mmio disk and keyboard found through ACPI instead of a device tree, from the DSDT's device objects (`_HID`) and their resources (`_CRS`)
- [x] UEFI on AArch64, part 5a: PCI Express found through the device tree or the ACPI MCFG (reader shared with the PC), its configuration space mapped where it lies above RAM, and the devices listed in the boot report
- [x] UEFI on AArch64, part 5b: virtio over PCI on AArch64 (the PC's `virtio_pci` transport): disk and keyboard as PCI devices in the windows (BARs) the firmware assigned, reached through a 48-bit address space
- [x] UEFI on AArch64, part 5b2: without firmware (the device-tree boot), number the bridges' buses and assign the devices' BARs from the host bridge's windows in the device tree
- [x] UEFI on AArch64, part 5b3: BARs the firmware assigned checked against the host bridge's windows (the device tree's `ranges`, or the ACPI host bridge's `_CRS`) before a driver maps them
- [x] UEFI on AArch64, part 5c1: the PC's NVMe driver on AArch64, with a boot run
- [x] UEFI on AArch64, part 5c2: the PC's xHCI driver (USB keyboard, mouse, stick) on AArch64, with a boot run
- [x] UEFI on AArch64, part 5c3: the PC's AHCI (SATA) driver on AArch64, with a boot run
- [x] UEFI on AArch64, part 5d: a bootable AArch64 disk image (GPT, EFI system partition with `BOOTAA64.EFI` and the signed kernel), booted from a plain disk in QEMU with edk2
- [x] Virtual machines on Apple Silicon Macs, part 1: under Apple's hypervisor (QEMU `-accel hvf -cpu host`, as UTM runs ARM virtual machines) every device access is one the hypervisor can emulate (a single `LDR`/`STR` without write-back); the disk image boots to the shell, with a boot run on Apple Silicon hosts
- [x] Virtual machines on Apple Silicon Macs, part 2: on AArch64 the kernel reads the boot disk's GPT and mounts the EFI system partition, as the PC does, so a VM with only the image disk starts HELLO.BIN
- [x] Virtual machines on Apple Silicon Macs, part 3: a random source in virtual machines without `RNDR` (Apple's processors have none): virtio-rng over PCI
- [x] Virtual machines on Apple Silicon Macs, part 4a: a HID report descriptor parser that finds a tablet's absolute X and Y and its buttons, and decodes its reports (host-tested, also on damaged and hostile descriptors); the pointer layer takes absolute positions
- [x] Virtual machines on Apple Silicon Macs, part 4b: the xHCI driver sets up a USB tablet (UTM's and QEMU's `usb-tablet`, which has no boot protocol): reads its report descriptor and moves the pointer from its reports; a boot run with a USB tablet
- [x] Virtual machines on Apple Silicon Macs, part 4c: the pointer on AArch64: the `virt` kernel sets up the pointer layer over its screen, and a pointer self-test boot run with a USB tablet on `virt`
- [x] Virtual machines on Apple Silicon Macs, part 5a: a virtio console over PCI (Apple's Virtualization framework gives a virtual machine its serial port this way): typed bytes reach the shell and everything written from then on goes out through it too, with a boot run
- [x] Virtual machines on Apple Silicon Macs, part 5b: no fixed device addresses on an ACPI-only boot (the board's PL011 written only if the SPCR names it, as Apple's Virtualization framework may have nothing there), and the boot report kept in memory and replayed to a virtio console when one is found
- [x] Virtual machines on Apple Silicon Macs, part 5c: Parallels Desktop, from what Parallels documents (no NVMe on Apple Silicon, so a SATA or virtio boot disk; a virtio GPU): the disk image's GPT partition found on a SATA disk under UEFI, with a USB keyboard and tablet, in a boot run; the virtual machines and what Wyrm OS uses of each in docs/HARDWARE.md
- [ ] Virtual machines on Apple Silicon Macs, part 6: the image checked in UTM and Parallels on a real Mac; results in docs/HARDWARE.md
- [x] ARM laptops, part 1: ACPI devices found by their _HID or _CID (as a string or an EISA ID, a _CID also as a package), with the device's own _CRS wherever it is in the device, in the DSDT and every SSDT (host-tested), as laptops name their USB controllers (generic xHCI ID `PNP0D10`)
- [x] ARM laptops, part 2: the xHCI driver on a register block named by ACPI (`PNP0D10`), not only on PCI
  Note: only inside the board's device window, polled, and only with cache-coherent DMA (`_CCA` 1); a controller without it is not used, as the kernel has no cache maintenance for DMA
- [ ] ARM laptops, part 3: checked on a real ARM laptop (for example Snapdragon X); results in docs/HARDWARE.md

## Desktop (after Phase 9)
Goal: a graphical desktop that can be booted and used with a mouse and keyboard in VMware,
VirtualBox, UTM and Parallels: a pointer, windows, a terminal window and first apps, in the
approved look of docs/DESIGN.md (clear glass, light and dark, adjustable corners, a dock).
Each step is checked by boot runs with screen dumps.
- [x] Shell command `clear`: empty the text console and put the prompt at the top
- [x] Drawing, part 1a: a drawing library on surfaces in memory: rectangles, lines and copies of other surfaces (with a transparent color), each clipped to a rectangle and the surface; host-tested against a model, with guard pixels around every surface
- [x] Drawing, part 1b: a back buffer in memory for the screen, with only the changed rectangles copied to the screen, and the text console drawing through it
- [x] Drawing, part 2: the mouse pointer drawn on the screen and moved by the mouse or tablet, with what lies under it restored; a boot run with a screen dump
- [x] Drawing, part 3a: text in any colour at any position and at an integer scale, clipped like the other drawing calls; host-tested against a model
- [x] Drawing, part 3b: the console's text size follows the screen (the largest scale that still gives 64 x 30 characters), so text stays readable on high-resolution screens
- [ ] Drawing, part 3c: a second, finer font of our own for large sizes (smooth diagonals and curves instead of enlarged pixels), used by the console and windows from scale 3 up
- [x] Screen mode: the loader picks the display's own size (its EDID's preferred timing) from the modes the firmware offers (GOP), up to 3840x2160, instead of the default; a boot run on a 1920x1080 display
- [x] Windows, part 1a: a window manager in memory: windows with a title bar (buttons on the left, the title centred) and rounded corners in the approved look, a stacking order (open, raise, move, close), drawing clipped to each window, and only changed parts redrawn; host-tested against a pixel model
- [x] Windows, part 1b: the windows on the screen: the shell command `desktop` draws the desktop through the back buffer with the pointer above it and moves the text console into a window; boot runs with a screen dump
- [x] Windows, part 2a: the mouse on the desktop: a press focuses and raises a window, the title bar drags it (kept on the screen), and a click on the close button is reported to the window's owner; host-tested
- [x] Windows, part 2b: the keyboard goes only to the focused window, a second window to try it with (`about`), and a boot run that drags and focuses windows with the tablet, checked by a screen dump
- [ ] Windows, part 2c: dragging redraws less: the window's pixels are moved on the screen and only the uncovered strip is drawn, so dragging stays smooth on a Raspberry Pi 4
- [ ] Windows, part 3: window system calls for programs (create a window, draw into its own surface, receive its own input), with a new permission; a program can never read or draw outside its own windows; checked by the user-mode boot runs
- [ ] Appearance settings: light and dark mode (and by time of day), the accent colour and the corner style, applied to every window, bar and button
- [ ] Glass, part 1: see-through panels over a wallpaper blurred once when it is set (a box blur run three times, close to a Gaussian), with the bright edge and top highlight of docs/DESIGN.md; host-tested
- [ ] Glass, part 2: the glass slider, from frosted to clear
- [ ] Terminal window: the shell runs in a window, several at once
- [ ] Top bar: the Wyrm OS mark, the active app's menus, the on-device AI badge, the light/dark switch, the date and the time
- [ ] Icons: our own icon set (docs/DESIGN.md), drawn at every dock size
- [ ] Dock, part 1: the dock with the apps, marks under open apps, starting and switching apps
- [ ] Dock, part 2: the ask field in the dock (Space opens it); it searches apps and files for now, and the AI later
- [ ] Dock, part 3: customizing the dock: add, remove and reorder apps, position left, bottom or right, icon size, hide until the pointer reaches it; kept on the disk
- [ ] Permission requests as their own window (Deny / Allow once), which a program cannot draw over or fake
- [ ] Wallpapers, part 1: photos from the disk, scaled to the screen
- [ ] Wallpapers, part 2: living scenes drawn by Wyrm OS itself, at a low frame rate, paused on battery, when covered or when "Reduce motion" is on, and following the time of day
- [ ] File browser: list the boot volume and open text files in a viewer window
- [ ] Desktop checked in VMware, VirtualBox, UTM and Parallels by the owner; results and screenshots in docs/HARDWARE.md

## Network (after the desktop)
Goal: wired networking in virtual machines, closed by default, with encrypted connections.
- [ ] Network card drivers, part 1: virtio-net (QEMU, UTM)
- [ ] Network card drivers, part 2: Intel e1000 and e1000e (VMware, VirtualBox)
- [ ] Ethernet, ARP, IPv4 and ICMP (`ping`), with a boot run on QEMU's user network
- [ ] UDP and DHCP: an address from the network at boot
- [ ] DNS: names to addresses
- [ ] TCP
- [ ] Socket system calls for programs, only with a new network permission; nothing listens unless asked
- [ ] Encrypted connections: TLS 1.3 with a post-quantum key exchange (ML-KEM) and 256-bit ciphers, following docs/SECURITY.md
- [ ] Shell commands: `ping`, `ip`, and fetching a web page over HTTPS
- [ ] USB Ethernet adapters (CDC-ECM/NCM), to get real laptops online without Wi-Fi
- [ ] Wi-Fi: research first (laptop chips need closed firmware), then split into steps

## Writing code on Wyrm OS (after the network)
Goal: Wyrm OS can be used to write, build and run programs on itself, one small step at
a time.
- [x] FAT32 writing, part 1: allocate and free cluster chains in every FAT copy, in an order that leaves at most lost space if the power fails part-way; host-tested on disk images, with writes cut off at every point
- [x] FAT32 writing, part 2a: create a file in the root directory and write its data (the data and its chain written before the directory entry that refers to them; a full root directory grows by a cluster); host-tested, with writes cut off at every point
- [x] FAT32 writing, part 2b: change or extend an existing file (new clusters filled and linked past the file's size before the size grows); host-tested, with writes cut off at every point
- [x] FAT32 writing, part 3a: delete files (the directory entry, with its long-name parts, before the chain); host-tested, with writes cut off at every point
- [x] FAT32 writing, part 3b: create and remove directories (a new directory's `.` and `..` entries written before its entry in the parent; only empty directories removed; in the root directory for now); host-tested, with writes cut off at every point
- [x] FAT32 writing, part 3c: keep the FSInfo free count and next-free hint, trusted only as hints (the count on the disk set to unknown before the FAT changes); host-tested, with writes cut off at every point
- [x] File system calls for programs, part 1: open, read and close files on the boot volume (`SYS_OPEN`, `SYS_READ`, `SYS_CLOSE`), each read checked against the permissions the program holds at that moment; checked by the user-mode boot runs on every board
- [x] File system calls for programs, part 2a: list the root directory (`SYS_LIST`), checked the same way
- [ ] File system calls for programs, part 2b: create and write files, checked the same way
- [ ] Larger programs: more code and data pages, a heap that grows on request, and arguments from the shell
- [ ] Shell commands for files: `ls`, `cat`, `cp`, `mv`, `rm`, `mkdir`
- [ ] A text editor (our own, a user program): open, edit, search and save a file, full-screen on the console
- [ ] A compiler that runs on Wyrm OS
  - Note: waiting for the owner's decision: write our own (for a subset of C), or port an existing one as a program running on Wyrm OS
- [ ] Edit, build and run a program entirely on Wyrm OS, checked by a boot run
- [ ] Coding help in the editor from the local AI service (after Phase 10's AI service)

## Running other software (after writing code on Wyrm OS)
Goal: more than our own programs run on Wyrm OS, each only with the permissions it is given.
- [ ] App kit: a library for Wyrm OS apps (windows in the desktop's look, the dock, permissions), with an example app
- [ ] Our own C library, part 1: memory, strings, formatted output and files over the Wyrm OS system calls
- [ ] A POSIX layer, part 1: the most used Unix calls (files, directories, processes, pipes, time), so ordinary C programs can be compiled for Wyrm OS
  - Note: waiting for the owner's decision on porting: may existing open-source programs be ported as apps (Wyrm OS's own code stays from scratch either way)?
- [ ] WebAssembly apps, part 1: our own WebAssembly interpreter, from the W3C specification, running sandboxed apps that work the same on ARM and PCs
- [ ] WebAssembly apps, part 2: the WASI interface, limited by the app's permissions
- [ ] Linux programs: running unchanged Linux programs through the Linux system call interface (research first, then split into steps)

## Phase 10 and beyond
- [ ] SMP: use all CPU cores
- [ ] Semantic file index and local AI service (see VISION.md)
- [ ] Audio, laptop power management (sleep, battery)
- [ ] Graphics card drivers, live glass blur, and video wallpapers (an AV1 decoder)
