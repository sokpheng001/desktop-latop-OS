<!--
  Project: OS-001
  Date: 2026-12-01
  Authors: kwan, oda, sokpheng001
-->

# `board/pc/`

x86_64 PCs with UEFI firmware: VMware Workstation and VirtualBox virtual machines, QEMU's `q35`
machine with OVMF, and real Intel/AMD laptops and desktops. `pc.mk` holds the build rules for
`make BOARD=pc`: the UEFI loader (`boot/uefi/`) is compiled with clang for the UEFI calling
convention and linked into `build/pc/esp/EFI/BOOT/BOOTX64.EFI` with lld-link; the kernel
(`arch/x86_64/`, for now its first stage) is compiled with clang for x86_64 ELF, linked at
physical 2 MiB with ld.lld and installed as `build/pc/esp/OS001/KERNEL.ELF`. `make BOARD=pc run`
boots that folder as a FAT disk in QEMU with OVMF; output appears on the serial port (COM1).

The loader loads the kernel, leaves the firmware and starts it with the memory map, the
screen and the ACPI root pointer. The kernel:

- loads its own GDT, TSS and IDT and reports what it was handed, and names the hypervisor it
  runs under (`VM:` line), if any;
- starts the page allocator over the usable RAM and switches to its own least-privilege page
  tables, with the CPU's protections on (NX, SMEP, SMAP, UMIP where available);
- shows its console on the UEFI framebuffer (and COM1);
- reads the ACPI tables and sets up the I/O APICs with every input masked;
- finds the PCI devices through the PCI Express configuration space (MCFG), behind
  bridges too, and once the drivers have run lists each device with its driver (or
  `no driver`): please send these `PCI:` lines when hardware is missing;
- reads SATA disks through AHCI (read-only) and mounts the FAT32 volume on each, or in each
  partition of a disk with a GUID Partition Table (in QEMU the test disk is the second SATA
  disk);
- reads NVMe SSDs (read-only) and mounts their FAT32 volumes the same way;
- switches itself off and restarts (`poweroff`, `reboot` in the shell) through ACPI: the boot report's `Power:` line says how, or that the firmware gives no way;
- reads virtio disks over PCI (`vblk0`, `vblk1`, read-only), as QEMU/KVM and Proxmox give them;
- takes keys from virtio keyboards over PCI (polled on the timer tick), as on those hosts;
- starts xHCI USB controllers, addresses the devices on their ports and reads what they are;
  USB keyboards work like the PS/2 one, USB mice move the kernel's pointer, and USB sticks
  are read like disks (`usb0`, `usb1`, read-only; their FAT32 volume or GPT partitions mounted);
- can run programs in ring 3 with system calls (`SYSCALL`), if the CPU is not open to
  Meltdown (the boot report says whether programs are allowed and why);
- starts `HELLO.BIN` (`user/x86_64/hello.S`) from the first FAT32 volume, allowed to print
  only, then the shell (`help` lists the commands) on the keyboard, screen and COM1;
- starts a 100 Hz tick from the local APIC timer and turns on the PS/2 keyboard.

`hal.c` implements the HAL's console, interrupts and timer for PCs. CPU exceptions are
reported on the console. `make run` uses QEMU's `-cpu max`, which has all of these
protections. Self-test kernels: `make BOARD=pc KERNEL_TEST=<name>` with `fault`, `stack`,
`pmm`, `rodata`, `nx`, `null`, `guard`, `irq`, `timer`, `ioapic`, `keyboard`, `smash`,
`heapsmash`, `kstack`, `disk` or `user`. The disk follows.

## Kernel signature

The loader starts only a kernel with a valid SLH-DSA-SHAKE-256s signature (FIPS 205) in
`\OS001\KERNEL.SIG`, checked against the public key built into the loader; otherwise it says
why on COM1 and the screen and halts. The build signs the kernel itself (`tools/slhsign.c`).
By default it makes a development key pair once, in `build/keys/kernel-dev.key` (readable by
its owner only) and `kernel-dev.pub`; `make distclean` deletes it, and the next build makes a
new one. The same key signs the AArch64 kernel for its UEFI loader (`make BOARD=virt uefi`). A release
build names its own key: `make BOARD=pc SIGN_KEY=/path/to/release` uses
`release.key` and `release.pub`, which must already exist. Secret keys are never committed.
The boot report names the key by the start of its public root: `Loader: kernel signature OK
(SLH-DSA-SHAKE-256s, key 1f2e3d4c5b6a7980...)`.

## Bootable image: USB stick, VMware and VirtualBox

`make BOARD=pc image` makes `build/pc/os001-pc.img`, a 64 MiB disk with a GUID Partition Table
and an EFI system partition holding `\EFI\BOOT\BOOTX64.EFI`, `\OS001\KERNEL.ELF` and its
signature `\OS001\KERNEL.SIG` (`tools/mkdisk.c`), and `build/pc/os001-pc.vmdk`, a VMware descriptor that uses that image as
its disk, and `build/pc/os001-pc.vhd`, the same disk as a fixed-size VHD for VirtualBox
(`tools/mkvhd.c`). Secure Boot must be off: the loader is not signed yet. The `pc-image` boot run boots
the image in QEMU and checks the image is unchanged afterwards; `pc-vhd` does the same with the
VHD.

- **USB stick** (erases the whole stick): on macOS find the stick with `diskutil list`, then
  `diskutil unmountDisk /dev/diskN` and `sudo dd if=build/pc/os001-pc.img of=/dev/rdiskN bs=1m`.
  Check `N` twice: `dd` overwrites whatever disk it is given. Boot the PC from the stick in
  its UEFI boot menu.
- **VMware Workstation**: create a virtual machine ("Other 64-bit"), set its firmware to UEFI
  with Secure Boot off, and add `os001-pc.vmdk` as an existing disk on a **SATA** controller
  (the kernel reads SATA disks through AHCI and NVMe SSDs; SCSI is not supported). Keep `os001-pc.img`
  next to the `.vmdk`. To see the boot report, add a serial port that writes to a file.
- **VirtualBox** (7.0 or later, on an x86_64 host: Windows, Linux or an Intel Mac; VirtualBox on
  Apple Silicon runs only ARM guests). Not yet checked on a real VirtualBox install; please
  report what each step shows. Checklist:
  1. New virtual machine: type **Other**, version **Other/Unknown (64-bit)**, no disk yet,
     1024 MB of memory or more.
  2. System > Motherboard: tick **Enable EFI**, set the chipset to **ICH9** (its ACPI tables
     give the PCI Express configuration space the kernel finds devices through; with PIIX3
     the boot report says `no PCI devices` and no disk is found), and leave **Secure Boot** off.
  3. Storage: on the **SATA (AHCI)** controller, add `os001-pc.vhd` as an existing hard disk
     (Virtual Media Manager > Add). A rebuilt image has a new disk ID: remove the old one from
     the Virtual Media Manager first.
  4. Serial Ports: enable Port 1 as **COM1**, mode **Raw File**, with a file path: the boot
     report is written there.
  5. Start it. Expected: the loader's lines and the boot report on the screen, `Part:   ahci0:
     GPT with 1 partition`, `Boot:   volume "OS-001 BOOT" on ahci0p1`, `HELLO.BIN` running,
     then the shell prompt; the PS/2 keyboard types into the shell.
  6. Send the `PCI:` lines (each device and its driver), and try `poweroff` and `reboot` in
     the shell (the `Power:` line says how they work).

The image also holds the user programs in its root folder. The kernel reads the disk's GUID
Partition Table, mounts the EFI system partition (`ahci0p1` on a SATA disk, `usb0p1` on a USB
stick) and starts `HELLO.BIN` from it, so the shell's `ls` and `run` work on the boot disk
itself. The loader tells the kernel which partition it was read from (`Boot:` in the boot
report), so on a PC whose own SSD has an EFI system partition the stick's volume is still the
one used.
