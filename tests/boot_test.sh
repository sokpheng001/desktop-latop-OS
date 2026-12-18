#!/bin/sh
# Project: Wyrm OS
# Date: 2026-11-25
# Authors: kwan, oda, sokpheng001
#
# Boot test: builds each kernel, boots it headless in QEMU and checks the serial
# console. QEMU never exits on its own, so each run is stopped as soon as its
# last expected line appears, or after BOOT_TIMEOUT seconds.
#
# A run is "<board>" or "<board>-<variant>":
#   el2    boot virt with virtualization on, so the kernel is entered at EL2
#   fault  self-test kernel (make KERNEL_TEST=fault): a deliberate exception must
#          be reported by the exception handler
#   abort  self-test kernel (make KERNEL_TEST=abort): a load from an unmapped address
#          must be reported as a data abort (translation fault) with FAR = the address
#   rodata self-test kernel: a write to a kernel constant must be a permission fault
#   nx     self-test kernel: a jump into kernel data must be an instruction abort
#          (permission fault): data is never executable
#   null   self-test kernel: a load from address 0 must be a translation fault
#   irq    self-test kernel (make KERNEL_TEST=irq): a software interrupt must go
#          through the interrupt controller, the IRQ vector and dispatch, and return;
#          an interrupt without a handler must be reported once and disabled
#   timer  self-test kernel (make KERNEL_TEST=timer): 50 timer ticks must arrive at
#          100 Hz, checked against the hardware counter
#   heap   self-test kernel (make KERNEL_TEST=heap): objects of every size class and
#          whole pages must not overlap, be reused after kfree, and bad frees refused
#   thread self-test kernel (make KERNEL_TEST=thread): three threads must take turns
#          in order, keep their registers across switches, and be freed on exit
#   sched  self-test kernel (make KERNEL_TEST=sched): three threads that never yield
#          must all get regular turns from the timer, then stop and be freed
#   user   self-test kernel (make KERNEL_TEST=user): programs run in user mode and use
#          system calls; bad pointers and unknown calls are refused; programs that
#          write their own code or read kernel memory are killed, the kernel lives on;
#          two copies of one program at the same addresses keep separate memory;
#          a program that gave up the console permission is refused printing;
#          a server answers two clients by message and a send to a program that
#          ends without receiving fails; a program seals and opens data with a key
#          from the kernel's key store, changed data, other handles and bad buffers
#          are refused, a destroyed key is dead, one program holds at most 8 keys,
#          and the keys a program still holds are wiped when it ends (rpi4: no keys
#          yet, the random generator is not strong)
#   pc     (board) x86_64 PC: OVMF firmware must start the Wyrm OS UEFI loader, which must
#          check the kernel's signature (KERNEL.SIG, SLH-DSA, made by the build),
#          load the kernel, leave the firmware and start it; the kernel must report the
#          memory map and screen it was handed, on COM1, after loading its own GDT and
#          IDT (pc-fault: an invalid opcode is reported with our GDT's selectors)
#          pc-pmm runs the pmm self-test below over the memory from UEFI; the allocator
#          must hold 900 MiB or more, and only pages the kernel can write
#   uefi, uefidt (virt only) UEFI firmware (edk2) must start the AArch64 loader
#          (make BOARD=virt uefi), which reports the UEFI version, 900-1024 MiB of free
#          memory and the firmware's ACPI tables (uefi) or, with ACPI off, its device
#          tree (uefidt), checks the kernel's signature and loads the kernel at its
#          addresses. uefi: with ACPI only, it must start the kernel without a device
#          tree; the kernel must take its RAM from the UEFI memory map, check and list
#          the ACPI tables (FACP, APIC, GTDT, SPCR among them), take its serial port
#          from the SPCR, its GICv2 from the MADT, its timer from the GTDT and its
#          virtio disk and keyboard from the DSDT, draw on the UEFI screen, start
#          HELLO.BIN from the disk and reach the shell. Both runs: the page allocator from the map as below, and the boot
#          messages on the 800x600 screen. uefidt: it must leave the firmware and start the
#          kernel at EL1 with that device tree (the same address in the kernel's DTB
#          line) and the UEFI memory map, which must boot as the normal virt run does,
#          up to the shell; the page allocator must take its RAM from that map (900 MiB
#          or more free) and keep memory for the firmware (more than 0 KiB)
#   uefigic3 (virt only) as uefi on a GICv3 machine: the GICv3 from the MADT
#   uefiboot (virt only) as uefipci with the disk image as the only disk: the loader
#          must find the GPT partition it was read from, and the kernel must read the
#          disk's GPT, mount that partition and start HELLO.BIN from it; a virtio
#          entropy device must seed the random generator (keys allowed)
#   uefihvf (virt only, Apple Silicon Macs) as uefiboot under Apple's hypervisor
#          (-accel hvf -cpu host, as UTM runs ARM virtual machines), on a GICv3 machine:
#          the hypervisor emulates the devices, so every device access must be one it
#          can decode, or QEMU stops. Skipped (not failed) on a host without the
#          hypervisor, such as the Linux CI runner
#   uefipci (virt only) as uefi with the disk and keyboard as virtio over PCI only:
#          both must be found and used through their firmware-assigned BARs above
#          512 GB (48-bit address space), and HELLO.BIN started from that disk
#   uefiimage (virt only) as uefi, booted from the GPT disk image (make BOARD=virt image)
#          as a plain disk instead of the ESP folder: edk2 must find the loader at the
#          removable-media path itself, and the image must stay unchanged
#   uefibad (virt only) the same with one bit of KERNEL.ELF changed: refused
#   gic3   (virt only) the normal boot on a GICv3 machine, entered at EL2
#   irqgic3 (virt only) the irq self-test below on a GICv3 machine
#   badsig, nosig, otherkey (pc only) the loader must refuse to start the kernel and
#          halt, before parsing it: one byte of KERNEL.ELF changed; KERNEL.SIG removed;
#          KERNEL.SIG made with a new key pair instead of the one the loader trusts
#   basecpu (pc only) the normal kernel on QEMU's basic CPU, with the hypervisor bit
#          cleared (no hypervisor may be named): the newer protections must
#          be reported unsupported (the other pc runs use -cpu max, where they are on)
#   fullhd (pc only) a 1920x1080 display: the console draws at scale 3, 106x36
#          characters, matching the host's rendering; the disks still work (the
#          screen's mapping must not reach other devices' registers)
#   pci    pc: the normal kernel with a device behind a PCI Express root port: the
#          scan must follow the bridge and find the device on its secondary bus.
#          virt: the normal kernel, started without firmware, with only PCI devices,
#          must find the configuration space in the device tree (QEMU's high ECAM,
#          above RAM), number the root port's bus, place every BAR in the device tree's
#          32-bit memory window, and use the disk behind the root port and the keyboard:
#          the test disk mounted and HELLO.BIN started from it
#   sata   (virt only) started without firmware, an AHCI controller with an empty CD
#          drive and the test disk: the CD skipped by its signature, the disk mounted
#   usbkbd pc: two USB keyboards, no PS/2 (see the case below). virt: started without
#          firmware, a USB keyboard and the test disk as a USB stick on an xHCI
#          controller: the stick mounted, and a typed line must come back exactly
#   nvme   pc: an NVMe SSD holding a copy of the boot image (see the case below).
#          virt: started without firmware, the test disk on an NVMe SSD as the only
#          disk: its BAR placed by the kernel, the disk mounted, HELLO.BIN started
#   image  (pc only) the normal kernel booted from the GPT disk image (make BOARD=pc
#          image) instead of the folder; the image must be unchanged afterwards
#   vhd    (pc only) the same from the fixed-size VHD made for VirtualBox
#          (wyrm-pc.vhd), read through QEMU's VHD driver; it must be unchanged too
#   guard  self-test kernel (pc only): a push into the unmapped page below the boot
#          stack must fault there and end in a double fault
#   ioapic self-test kernel (pc only): a device interrupt (the 8254 on ISA IRQ 0) must
#          reach its handler through the I/O APIC set up from the ACPI MADT, and stop
#          when masked; every pc run also checks the ACPI and I/O APIC report
#   irq, timer on pc: the same checks through the local APIC (a self-IPI, and its timer
#          against the time-stamp counter, both measured with the 8254)
#   rodata, nx, null on pc: the same checks against the kernel's own page tables, with
#          the address in CR2
#   stack  self-test kernel (pc only): an exception with a broken stack pointer must end
#          in a double fault reported from the double fault's own stack (TSS IST)
#   shell  the normal kernel (virt): commands typed at its shell through QMP must give
#          the right answers (version, ls, cat, run with an argument, echo, unknown)
#   desktop the normal kernel (virt, pc): the shell command desktop must move the
#          console into a window over the desktop; a screen dump must show the desktop,
#          the window's frame, buttons and title bar, and the console's background inside
#   windows (pc only) desktop and about, then the tablet drags the About window and
#          clicks the console's: keys typed while About has the focus must not reach the
#          shell, and the screen dump must show the windows where they were moved
#   keyboard self-test kernel (make KERNEL_TEST=keyboard; virt, and pc with the PS/2
#          keyboard through the I/O APIC): once it is
#          ready, a line typed through QMP (tests/send_keys.py) must come back exactly
#   disk   self-test kernel (make KERNEL_TEST=disk): the test disk's
#          signature must be read, sectors written at its end read back the same,
#          and out-of-range requests refused
#   pmm    self-test kernel (make KERNEL_TEST=pmm): every free page must be handed out
#          once, written, and returned; double and misaligned frees are refused
#   smash  self-test kernel (make KERNEL_TEST=smash): a buffer overflow on the stack
#          must be caught by the stack canary, and the system halted
#   heapsmash self-test kernel (make KERNEL_TEST=heapsmash): a heap buffer overflow
#          into a freed neighbour must be caught when that block is handed out next
#   kstack self-test kernel (make KERNEL_TEST=kstack): a thread that runs past the end
#          of its stack must be caught when it is switched away from, and the system
#          halted
#
# The normal kernels (virt, virt-el2, rpi4, pc) show their boot messages on the screen
# (QEMU's ramfb on virt, the firmware framebuffer on the Pi, the UEFI GOP framebuffer on
# the PC); a screen dump taken through
# QMP (tests/screen_check.py) must match the host's rendering of the first lines.

set -u

QEMU=${QEMU:-qemu-system-aarch64}
BOOT_TIMEOUT=${BOOT_TIMEOUT:-10}
RUNS=${RUNS:-"virt virt-el2 rpi4 virt-fault rpi4-fault virt-abort rpi4-abort virt-irq rpi4-irq virt-timer rpi4-timer virt-pmm rpi4-pmm virt-rodata rpi4-rodata virt-nx rpi4-nx virt-null rpi4-null virt-heap rpi4-heap virt-thread rpi4-thread virt-sched rpi4-sched virt-user rpi4-user virt-disk rpi4-disk virt-keyboard virt-shell virt-desktop virt-pci virt-nvme virt-usbkbd virt-usbtablet virt-sata virt-vconsole virt-xhciacpi pc pc-basecpu pc-fullhd pc-pci pc-fault pc-stack pc-pmm pc-rodata pc-nx pc-null pc-guard pc-irq pc-timer pc-ioapic pc-keyboard pc-disk pc-user pc-shell pc-desktop pc-windows pc-poweroff pc-reboot pc-nvme pc-usb pc-usbkbd pc-usbmouse pc-usbtablet pc-usbstick pc-usbboot pc-virtio pc-virtkbd pc-image pc-vhd pc-badsig pc-nosig pc-otherkey virt-uefi virt-uefiimage virt-uefidt virt-uefibad virt-uefigic3 virt-uefipci virt-uefiboot virt-uefihvf virt-uefisata virt-gic3 virt-irqgic3 virt-smash rpi4-smash pc-smash virt-heapsmash rpi4-heapsmash pc-heapsmash virt-kstack rpi4-kstack pc-kstack"}
LOG_DIR=build/test
MAKE=${MAKE:-make}
QEMU_X86=${QEMU_X86:-qemu-system-x86_64}
# x86 PCs are emulated (not virtualized) and boot through UEFI firmware: allow longer.
PC_BOOT_TIMEOUT=${PC_BOOT_TIMEOUT:-40}
# UEFI firmware for the pc runs (the same search as board/pc/pc.mk).
OVMF=${OVMF:-$(for f in /opt/homebrew/share/qemu/edk2-x86_64-code.fd \
    /usr/local/share/qemu/edk2-x86_64-code.fd /usr/share/qemu/edk2-x86_64-code.fd \
    /usr/share/ovmf/OVMF.fd /usr/share/OVMF/OVMF.fd; do [ -f "$f" ] && echo "$f" && break; done)}
# pc-image: firmware code with its own variable store (a pair from one build), as a real
# PC has. Without one, OVMF keeps its variables in an NvVars file it writes to the EFI
# system partition, which would change the image under test.
OVMF_PAIR=$(for d in /opt/homebrew/share/qemu/edk2-x86_64-code.fd:/opt/homebrew/share/qemu/edk2-i386-vars.fd \
    /usr/local/share/qemu/edk2-x86_64-code.fd:/usr/local/share/qemu/edk2-i386-vars.fd \
    /usr/share/OVMF/OVMF_CODE_4M.fd:/usr/share/OVMF/OVMF_VARS_4M.fd; do
    [ -f "${d%%:*}" ] && [ -f "${d#*:}" ] && echo "$d" && break; done)
PYTHON=${PYTHON:-python3}
# pc: QEMU without KVM names itself through the hypervisor CPUID leaf.
PC_VM_LINE='VM:     QEMU (TCG emulation) (signature "TCGTCGTCGTCG")'
# PCI Express devices for virt-pci and virt-uefi: a root port with a virtio RNG behind
# it, and a second virtio RNG on bus 0.
VIRT_PCI_DEVICES="-device pcie-root-port,id=rp1,chassis=1,bus=pcie.0,addr=0x2
              -device virtio-rng-pci,bus=rp1 -device virtio-rng-pci,bus=pcie.0,addr=0x3"

# UEFI firmware for 64-bit ARM (virt-uefi runs), as the Makefile's UEFI_FW_AA64.
UEFI_FW_AA64=${UEFI_FW_AA64:-$(for f in /opt/homebrew/share/qemu/edk2-aarch64-code.fd \
    /usr/local/share/qemu/edk2-aarch64-code.fd /usr/share/qemu/edk2-aarch64-code.fd \
    /usr/share/AAVMF/AAVMF_CODE.fd; do [ -f "$f" ] && echo "$f" && break; done)}

# What the keyboard run types: capitals and shifted symbols exercise Shift.
KEYS_TEXT='Hello, Wyrm OS! a+b=(c) "ok"? [x]_y'

# The shell's prompt (include/shell.h), and the commands the shell run types ("\b" is
# Backspace: "echo Hi theX\bre" must print "Hi there").
SHELL_PROMPT="wyrm> "
SHELL_INPUT='version\nls\ncat HELLO.TXT\ncat CONTROL.TXT\nrun HELLO.BIN 41\necho Hi theX\bre\nbogus\nclear\necho screen  cleared\n'

# Screen mode of both boards (board/*/board.h), the console's character cell height and
# background color (include/fbcon.h), and the banner the kernel prints first.
SCREEN_W=1024
SCREEN_H=768
CELL_H=20
CELL_W=12 # FBCON_CELL_W(2): these screens all use the console scale 2
CONSOLE_BG=000030
BANNER="$(sed -n 's/^#define WYRM_NAME *"\(.*\)"/\1/p' include/version.h) $(sed -n \
    's/^#define WYRM_VERSION *"\(.*\)"/\1/p' include/version.h)"

mkdir -p "$LOG_DIR"
status=0

# The reference screens are drawn on the host by the same console code (fbcon_test).
if ! sh tests/fbcon_test.sh > "$LOG_DIR/fbcon-build.log" 2>&1; then
    echo "  FAIL    boot: cannot build the screen reference (see $LOG_DIR/fbcon-build.log)"
    exit 1
fi

board_name() {
    case "$1" in
    virt) echo "qemu-virt" ;;
    rpi4) echo "raspberry-pi-4" ;;
    pc) echo "pc (x86_64, UEFI)" ;;
    esac
}

# RAM the kernel must find in the Device Tree. virt: QEMU's own DTB (-m 1G).
# rpi4: QEMU fills the memory node with the RAM below the VideoCore split.
board_ram() {
    case "$1" in
    virt) echo "RAM:    1024 MiB in 1 region" ;;
    rpi4) echo "RAM:    960 MiB in 1 region" ;;
    esac
}

# Pages the allocator tracks: all of the RAM above, in 4 KB pages.
board_pages() {
    case "$1" in
    virt) echo "free of 262144 (4 KB each)" ;;
    rpi4) echo "free of 245760 (4 KB each)" ;;
    esac
}

# Lines every kernel must print; the kernel must always end up at EL1. Both boards
# also boot with the 64 MiB FAT32 test disk from the Makefile and must find it.
common_expect() {
    # pc: OVMF starts our UEFI loader, which loads the kernel at 2 MiB, leaves the
    # firmware and starts it; the kernel reports what it was handed. (OVMF's vendor string
    # varies: "EDK II" from Homebrew, "Debian distribution of EDK II".)
    if [ "$1" = pc ]; then
        printf '%s\n' "$(sed -n 's/^#define WYRM_NAME *"\(.*\)"/\1/p' include/version.h) UEFI loader" \
            "UEFI:   2." ", firmware " "EDK II" \
            "Loader: kernel signature OK (SLH-DSA-SHAKE-256s, key " \
            'Loader: kernel \WYRM\KERNEL.ELF, ' \
            ", entry 0x0000000000200000" "Loader: left UEFI, starting the kernel" "$BANNER" \
            "Board:  pc (x86_64, UEFI)" "CPU:    own GDT, TSS and IDT loaded" \
            "$PC_VM_LINE" \
            "Kernel: 0x0000000000200000 - " " MiB usable in " \
            "Screen: " " pixels at 0x" "(from UEFI)" "Pages:  " "kept for now: " \
            "MMU:    own 4-level page tables" " firmware pages released; " \
            "APIC:   local APIC " "legacy PIC masked" "Loader: ACPI root pointer at 0x" \
            "ACPI:   revision 2, OEM BOCHS" "IOAPIC: 0 at 0x00000000fec00000, GSI 0" \
            "GSI 0 and up; 24 device interrupts, all masked" "ISA IRQ 0 -> GSI 2" \
            "Console: 106x40 characters on the screen" "Timer:  100 Hz tick, APIC timer " \
            "Keys:   PS/2 keyboard (i8042) on ISA IRQ 1, vector 49" \
            " devices, configuration space at 0x00000000e0000000, buses 0-255" \
            "PCI:    00:1f.2 8086:2922 SATA (AHCI), driver ahci" \
            "PCI:    00:00.0 8086:29c0 host bridge, needs no driver" \
            "PCI:    00:1f.3 8086:2930 SMBus, no driver" " devices without a working driver" \
            "Disk:   ahci1: \"QEMU HARDDISK\", 64 MiB, read-only" \
            "FS:     FAT32 volume \"WYRMOS TEST\" on ahci1" \
            "Hello from Wyrm OS on x86_64!"
        return
    fi
    printf '%s\n' "Board:  $(board_name "$1")" "EL:     1" "$(board_ram "$1")" \
        "$(board_pages "$1")" "MMU:    on, caches on" "Hello from Wyrm OS!" \
        "Timer:  100 Hz tick" " ms, ticking"
    case "$1" in
    virt) printf '%s\n' "Disk:   virtio block device at 0x" "131072 sectors (65536 KiB)" \
        "virtio: 32 slots, 2 in use" "Keys:   QEMU Virtio Keyboard at 0x" 'FS:     FAT32 volume "WYRMOS TEST" on vda' \
        "Screen: 1024x768 ramfb, 32-bit pixels at 0x" "Console: 85x38 characters on the screen" ;;
    rpi4) printf '%s\n' "Disk:   SD card (SDSC) at 0x" "131072 sectors (65536 KiB)" \
        'FS:     FAT32 volume "WYRMOS TEST" on sd0' \
        "Screen: 1024x768 firmware framebuffer, 32-bit pixels at 0x" \
        "Console: 85x38 characters on the screen" ;;
    esac
}

# "NAME SIZE bytes adler32 SUM" for a file in tests/disk/, as the FAT32 self-test prints
# it after reading the file from the disk: Adler-32 from RFC 1950, section 8.2.
# The shell's ls line for a file on the test disk: its size, right-aligned in 8 columns.
ls_line() {
    printf '%8d  %s' "$(wc -c < "tests/disk/$1")" "$1"
}

disk_file() {
    sum=$(od -An -v -tu1 "tests/disk/$1" |
        awk 'BEGIN { a = 1; b = 0 }
             { for (i = 1; i <= NF; i++) { a = (a + $i) % 65521; b = (b + a) % 65521 } }
             END { printf "%x", b * 65536 + a }')
    echo "$1 $(wc -c < "tests/disk/$1" | tr -d ' ') bytes adler32 $sum"
}

# Name of the board's disk, as the kernel registers it.
board_disk() {
    case "$1" in
    virt) echo vda ;;
    rpi4) echo sd0 ;;
    esac
}

# What user/<arch>/hello.S prints when it runs.
HELLO_BIN_LINE="Hello from HELLO.BIN, loaded from disk!"

# A normal kernel (no self-test) starts HELLO.BIN from the disk once it is up.
# ...waits for it to end, then starts the shell.
# (pc: from the test disk, ahci1.)
first_program_expect() {
    # The whole line: the kernel prints it before the program can run, so the program's
    # output must not land inside it.
    disk=$(board_disk "$1")
    [ "$1" = pc ] && disk=ahci1
    printf '%s\n' "Exec:   starting HELLO.BIN from $disk" "$HELLO_BIN_LINE"
    printf '%s\n' "Shell:  type help for the commands" "$SHELL_PROMPT"
}

# The random number generator's seed on each board in QEMU: virt's Device Tree has a
# 256-bit /chosen/rng-seed; the Cortex-A72 (both ARM boards) has no RNDR, and the raspi4b
# machine passes no seed; -cpu max has RDSEED. Without a strong source keys are refused.
random_expect() {
    case "$1" in
    virt) echo "Random: 256 bits from DT rng-seed, keys allowed" ;;
    pc) echo "Random: 256 bits from RDSEED, keys allowed" ;;
    *) echo "Random: no strong source, keys refused" ;;
    esac
}

# The console shows the boot messages: its first three lines (an empty one, the banner,
# the board) must match the host's rendering pixel for pixel, and the strip below the
# last whole line must have the background color. When the boot report is longer than
# the screen (the pc), it has scrolled: the three lines that should now be at the top
# are taken from the serial log, which gets the same text. Sets screen_bad.
check_screen() {
    if [ -n "$screen_lines" ]; then
        # the run says what the top rows show: compare just those
        sw=$SCREEN_W sh_=$SCREEN_H
        [ "$board" = pc ] && sw=1280 sh_=800
        ref="$LOG_DIR/screen-ref-$run.ppm"
        top1=${screen_lines%%|*} top2=${screen_lines#*|}
        if build/host/fbcon_test render "$ref" $sw $sh_ "$top1" "$top2"; then
            screen_bad=$($PYTHON tests/screen_check.py "$qmp" "$LOG_DIR/screen-$run.ppm" \
                $sw $sh_ --ref "$ref" 0 $((2 * CELL_H)) \
                "$((sw - 1)),$((sh_ - 1))=$CONSOLE_BG" 2>&1) ||
                screen_bad=${screen_bad:-"screen check failed"}
        else
            screen_bad="cannot render the reference screen"
        fi
    elif [ -n "$screen_pixels" ]; then
        # the run says which pixels must have which color (the mouse pointer's arrow)
        sw=$SCREEN_W sh_=$SCREEN_H
        [ "$board" = pc ] && sw=1280 sh_=800
        # shellcheck disable=SC2086 # screen_pixels holds several pixels on purpose
        screen_bad=$($PYTHON tests/screen_check.py "$qmp" "$LOG_DIR/screen-$run.ppm" \
            $sw $sh_ $screen_pixels 2>&1) || screen_bad=${screen_bad:-"screen check failed"}
    elif [ -z "$variant" ] || [ "$variant" = el2 ] || [ "$run" = virt-uefidt ] ||
        [ "$run" = virt-uefi ] || [ "$run" = pc-fullhd ]; then
        ref="$LOG_DIR/screen-ref-$run.ppm"
        # pc: the screen mode OVMF picks in QEMU (1280x800); virt-uefidt: the one edk2
        # gives its ramfb screen (800x600), which the kernel keeps; the others: board.h.
        sw=$SCREEN_W sh_=$SCREEN_H
        [ "$board" = pc ] && sw=1280 sh_=800
        [ "$board" = virt ] && [ -n "$uefi_aa64" ] && sw=800 sh_=600
        # pc-fullhd: a 1920x1080 display, where the console draws at scale 3
        cw=$CELL_W ch=$CELL_H
        [ "$run" = pc-fullhd ] && sw=1920 sh_=1080 cw=18 ch=30
        top1="" top2="$BANNER" top3="Board:  $(board_name "$board")"
        # the screen rows the kernel has used: its lines from the empty one before the
        # banner (a line longer than the screen is wide takes several rows), the last
        # one the row the cursor is on
        kernel_text=$(tr -d '\r' < "$log" | awk -v b="$BANNER" -v cols=$((sw / cw)) \
            '$0 == b && !f { f = 1; print "" }
             f { if ($0 == "") print ""
                 for (i = 1; i <= length($0); i += cols) print substr($0, i, cols) }')
        rows=$(($(printf '%s\n' "$kernel_text" | wc -l) + 0))
        scrolled=$((rows - sh_ / ch))
        if [ "$scrolled" -gt 0 ]; then
            top1=$(printf '%s\n' "$kernel_text" | sed -n "$((scrolled + 1))p")
            top2=$(printf '%s\n' "$kernel_text" | sed -n "$((scrolled + 2))p")
            top3=$(printf '%s\n' "$kernel_text" | sed -n "$((scrolled + 3))p")
        fi
        if build/host/fbcon_test render "$ref" $sw $sh_ "$top1" "$top2" "$top3"; then
            screen_bad=$($PYTHON tests/screen_check.py "$qmp" "$LOG_DIR/screen-$run.ppm" \
                $sw $sh_ --ref "$ref" 0 $((3 * ch)) \
                "$((sw - 1)),$((sh_ - 1))=$CONSOLE_BG" 2>&1) ||
                screen_bad=${screen_bad:-"screen check failed"}
        else
            screen_bad="cannot render the reference screen"
        fi
    fi
}

for run in $RUNS; do
    board=${run%%-*}
    variant=
    case "$run" in *-*) variant=${run#*-} ;; esac

    make_args="BOARD=$board"
    qemu_cmd=$QEMU
    timeout=$BOOT_TIMEOUT
    [ "$board" = pc ] && timeout=$PC_BOOT_TIMEOUT
    type_when=
    type_text=
    screen_lines=
    screen_pixels=
    type_device=
    pointer_steps=
    must_exit=
    forbid=
    screen_bad=
    boots=
    refused=
    pc_cpu=max
    build_dir="build/$board"
    machine_opts=
    pc_extra=
    virt_extra=
    virt_pci_only=
    virt_pci_direct=
    pc_boot= # default: the ESP folder of the variant's own build (set below)
    pc_boot_fmt=raw
    pc_firmware="-drive if=pflash,format=raw,readonly=on,file=$OVMF"
    uefi_aa64=
    uefi_esp="build/virt/uefi/esp"
    uefi_drive= # default: the ESP folder (set below)
    virt_cpu="-cpu cortex-a72"
    virt_image_only=
    virt_sata= # virt-uefisata: the disk image on SATA
    vcon_expect= # lines the virtio console's output must hold (virt-vconsole)
    expect=$(common_expect "$board")
    case "$variant" in
    "")
        if [ "$board" = pc ]; then
            expect=$(printf '%s\n' "$expect" "NX on, SMEP on, SMAP on, UMIP on")
        fi
        expect=$(printf '%s\n' "$expect" "$(random_expect "$board")" \
            "$(first_program_expect "$board")")
        ;;
    pci)
        if [ "$board" = virt ]; then
            # Only PCI devices, and no firmware: the kernel must number the root
            # port's bus and place every BAR itself, then use the disk behind the port.
            # The test disk behind a root port, a keyboard and a transitional virtio
            # RNG on bus 0.
            virt_pci_direct="-device pcie-root-port,id=rp1,chassis=1,bus=pcie.0,addr=0x2
              -device virtio-blk-pci,drive=disk0,bus=rp1,disable-legacy=on
              -device virtio-keyboard-pci,addr=0x3 -device virtio-rng-pci,addr=0x4"
            expect=$(printf '%s\n' "$expect" | grep -vF -e "virtio: 32 slots" \
                -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x")
            expect=$(printf '%s\n' "$expect" "virtio: 32 slots, 0 in use" \
                "PCI:    set up without firmware: 1 bridge bus, memory window 0x0000000010000000, 751 MiB" \
                "PCI:    5 devices, configuration space at 0x0000004010000000, buses 0-255" \
                "PCI:    2 memory windows: 0x0000000010000000 751 MiB 0x0000008000000000 524288 MiB" \
                'Keys:   virtio keyboard "QEMU Virtio Keyboard" at 00:03.0, polled' \
                "Disk:   virtio block device at 01:00.0, 131072 sectors (65536 KiB)" \
                "PCI:    00:00.0 1b36:0008 host bridge, needs no driver" \
                "PCI:    00:02.0 1b36:000c PCI bridge, needs no driver" \
                "PCI:    00:03.0 1af4:1052 other, driver virtio-input" \
                "Random: 256 bits from virtio-rng at 00:04.0, keys allowed" \
                "PCI:    00:04.0 1af4:1005 other, driver virtio-rng" \
                "PCI:    01:00.0 1af4:1042 storage, driver virtio-blk" \
                'FS:     FAT32 volume "WYRMOS TEST" on vda' \
                "$(first_program_expect virt)") # last: the run waits for it
            forbid="(MCFG)"
        else
        # pc: a device behind a PCI Express root port (a bridge) must be found on the
        # bridge's secondary bus.
        pc_extra="-device pcie-root-port,id=rp1,chassis=1,bus=pcie.0,addr=0x2
              -device virtio-rng-pci,bus=rp1"
        expect=$(printf '%s\n' "$expect" "PCI:    00:02.0 1b36:000c PCI bridge, needs no driver" \
            "PCI:    01:00.0 1af4:1044 other, no driver" "PCI:    7 devices," \
            "PCI:    3 of 7 devices without a working driver" "$(first_program_expect pc)")
        fi
        ;;
    usb)
        # pc only: an xHCI USB controller (QEMU's qemu-xhci) with a keyboard, a tablet and
        # a USB 1.1 keyboard (full speed) must be taken over, reset and started; every
        # device must be addressed and its device descriptor read.
        pc_extra="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
              -device usb-tablet,bus=xhci.0 -device usb-kbd,bus=xhci.0,usb_version=1"
        expect=$(printf '%s\n' "$expect" "1b36:000d USB, driver xhci" "USB:    xHCI 1." \
            ", 8 ports, 64 slots; 3 of 3 devices set up" \
            "USB:    port 5, high speed: 0627:0001, USB 2.00, class 00/00/00, keyboard" \
            "USB:    port 6, high speed: 0627:0001, USB 2.00, class 00/00/00" \
            "USB:    port 7, full speed: 0627:0001, USB 2.00, class 00/00/00, keyboard" \
            "$(first_program_expect pc)")
        ;;
    usbstick)
        # pc only: two USB sticks (QEMU's usb-storage), one holding a copy of the test disk
        # and one a copy of the boot disk image (make BOARD=pc image), as when the PC
        # boots from a stick, must be set up over Bulk-Only Transport, identified with SCSI
        # commands (a disk, its model and size) and read: the test disk's FAT32 volume
        # mounted as usb0, the boot stick's GPT checked and its partition mounted, and the
        # disk self-test's reads (multi-block reads equal to single-block ones, bad
        # requests and writes refused) passed on both. The copies must stay unchanged; as
        # in the nvme run, OVMF gets its own variable store.
        make_args="$make_args KERNEL_TEST=disk all image"
        build_dir="build/$board-test-disk"
        stick_img="$LOG_DIR/stick-$run.img"
        stick2_img="$LOG_DIR/stick2-$run.img"
        if [ -z "$OVMF_PAIR" ]; then
            echo "  FAIL    boot $run: no UEFI firmware with a separate variable store found"
            status=1
            continue
        fi
        mkdir -p "$LOG_DIR"
        cp "${OVMF_PAIR#*:}" "$LOG_DIR/vars-$run.fd"
        pc_firmware="-drive if=pflash,format=raw,readonly=on,file=${OVMF_PAIR%%:*}
              -drive if=pflash,format=raw,file=$LOG_DIR/vars-$run.fd"
        pc_extra="-device qemu-xhci,id=xhci
              -drive if=none,id=stick,format=raw,file=$stick_img
              -device usb-storage,bus=xhci.0,drive=stick,removable=on
              -drive if=none,id=stick2,format=raw,file=$stick2_img
              -device usb-storage,bus=xhci.0,drive=stick2,removable=on"
        expect=$(printf '%s\n' "$expect" "USB:    xHCI 1." \
            ", 8 ports, 64 slots; 2 of 2 devices set up" \
            ", class 00/00/00, storage" \
            "\"QEMU QEMU HARDDISK\", 64 MiB in 512-byte blocks, removable, read-only" \
            "FS:     FAT32 volume \"WYRMOS TEST\" on usb0" \
            "Part:   usb1: GPT with 1 partition" \
            "FS:     FAT32 volume \"WYRM OS\" on usb1p1" \
            "Self-test: USB usb0 reads OK, bad requests and writes refused" \
            "Self-test: USB usb1 reads OK, bad requests and writes refused" \
            "Self-test: AHCI disk OK")
        ;;
    usbboot)
        # pc only: the normal kernel booted by OVMF from a USB stick holding a copy of the
        # boot disk image, as on a real PC. The test disk's volume is mounted first, and an
        # NVMe SSD holds another copy whose partition has a different GUID (as a PC's own
        # EFI system partition), mounted before the stick: the kernel must pick the stick's
        # partition by the GUID the loader passed, and start HELLO.BIN and the shell from
        # it. The copies must stay unchanged.
        make_args="$make_args all image"
        stick_img="$LOG_DIR/stick-$run.img"
        if [ -z "$OVMF_PAIR" ]; then
            echo "  FAIL    boot $run: no UEFI firmware with a separate variable store found"
            status=1
            continue
        fi
        mkdir -p "$LOG_DIR"
        cp "${OVMF_PAIR#*:}" "$LOG_DIR/vars-$run.fd"
        pc_firmware="-drive if=pflash,format=raw,readonly=on,file=${OVMF_PAIR%%:*}
              -drive if=pflash,format=raw,file=$LOG_DIR/vars-$run.fd"
        nvme_img="$LOG_DIR/nvme-$run.img"
        pc_extra="-device qemu-xhci,id=xhci
              -drive if=none,id=stick,format=raw,file=$stick_img
              -device usb-storage,bus=xhci.0,drive=stick,removable=on
              -drive if=none,format=raw,file=$nvme_img,id=nvm0
              -device nvme,serial=WYRMTEST,drive=nvm0"
        expect=$(printf '%s\n' "$expect" "Loader: booted from GPT partition" \
            "FS:     FAT32 volume \"WYRMOS TEST\" on ahci1" \
            "FS:     FAT32 volume \"WYRM OS\" on nvme0p1" \
            "Part:   usb0: GPT with 1 partition" \
            "FS:     FAT32 volume \"WYRM OS\" on usb0p1" \
            "Boot:   volume \"WYRM OS\" on usb0p1, the partition the loader was read from" \
            "Exec:   starting HELLO.BIN from usb0p1" "$HELLO_BIN_LINE" \
            "Shell:  type help for the commands" "$SHELL_PROMPT")
        ;;
    virtio)
        # pc only: two virtio block devices over PCI (QEMU's virtio-blk-pci, as on
        # QEMU/KVM and Proxmox), one modern-only and one transitional (QEMU's default),
        # each holding a copy of the test disk (the second one grown, sparse, to 3 TiB, so
        # its capacity needs both halves of the 64-bit field): found through their virtio capabilities,
        # set up, mounted (vblk0, vblk1), and passing the disk self-test's reads. The
        # copies must stay unchanged: OVMF gets its own variable store (without one it
        # writes an NvVars file to a FAT volume it finds on a virtio disk).
        make_args="$make_args KERNEL_TEST=disk"
        build_dir="build/$board-test-disk"
        stick_img="$LOG_DIR/vblk0-$run.img"
        stick2_img="$LOG_DIR/vblk1-$run.img"
        if [ -z "$OVMF_PAIR" ]; then
            echo "  FAIL    boot $run: no UEFI firmware with a separate variable store found"
            status=1
            continue
        fi
        mkdir -p "$LOG_DIR"
        cp "${OVMF_PAIR#*:}" "$LOG_DIR/vars-$run.fd"
        pc_firmware="-drive if=pflash,format=raw,readonly=on,file=${OVMF_PAIR%%:*}
              -drive if=pflash,format=raw,file=$LOG_DIR/vars-$run.fd"
        pc_extra="-drive if=none,id=vd0,format=raw,file=$stick_img
              -device virtio-blk-pci,drive=vd0,disable-legacy=on
              -drive if=none,id=vd1,format=raw,file=$stick2_img
              -device virtio-blk-pci,drive=vd1"
        expect=$(printf '%s\n' "$expect" "1af4:1042 storage, driver virtio-blk" "1af4:1001 storage, driver virtio-blk" \
            "Disk:   vblk0: virtio at 00:02.0, 64 MiB, read-only" \
            "Disk:   vblk1: virtio at 00:03.0, 3145728 MiB, read-only" \
            "FS:     FAT32 volume \"WYRMOS TEST\" on vblk0" \
            "FS:     FAT32 volume \"WYRMOS TEST\" on vblk1" \
            "Self-test: virtio vblk0 reads OK, bad requests and writes refused" \
            "Self-test: virtio vblk1 reads OK, bad requests and writes refused" \
            "Self-test: AHCI disk OK")
        ;;
    usbmouse)
        # pc only: the pointer self-test kernel on a PC without PS/2 (QEMU's i8042=off)
        # with a USB keyboard and a USB boot mouse: the pointer starts in the middle of the
        # 1280x800 screen; two moves and a left press, then a move far past the left edge
        # and a right press, must be seen at exactly these positions.
        type_when="Self-test: pointer ready"
        pointer_steps="move:100,50 move:-30,20 click:left move:-2000,0 click:right"
        machine_opts=",i8042=off"
        make_args="$make_args KERNEL_TEST=pointer"
        build_dir="build/$board-test-pointer"
        pc_extra="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
              -device usb-mouse,bus=xhci.0"
        expect=$(printf '%s\n' "$expect" | grep -vF "PS/2 keyboard (i8042)")
        expect=$(printf '%s\n' "$expect" \
            "USB:    port 5, high speed: 0627:0001, USB 2.00, class 00/00/00, keyboard" \
            "USB:    port 6, high speed: 0627:0001, USB 2.00, class 00/00/00, mouse" \
            "Self-test: pointer ready at 640,400" \
            "Self-test: pointer press 1 at 710,470, buttons 1" \
            "Self-test: pointer press 2 at 0,470, buttons 2" "Self-test: pointer done")
        ;;
    xhciacpi)
        # virt only: the xHCI driver on a register block named by ACPI (PNP0D10), as
        # on ARM laptops, whose USB controllers are not on PCI. QEMU's AArch64 machine
        # cannot add ACPI tables, so the self-test kernel hands the PCI controller's
        # registers to that path instead of the PCI one, first without a _CCA (refused:
        # its DMA may not be coherent), then with _CCA One; the keyboard and the test
        # disk as a USB stick must be set up through it, and the stick's volume mounted.
        make_args="$make_args KERNEL_TEST=xhci-acpi"
        build_dir="build/$board-test-xhci-acpi"
        virt_pci_direct="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
              -device usb-storage,bus=xhci.0,drive=disk0"
        expect=$(printf '%s\n' "$expect" | grep -vF -e "virtio: 32 slots" \
            -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x" \
            -e "131072 sectors (65536 KiB)" -e " on vda")
        expect=$(printf '%s\n' "$expect" "virtio: 32 slots, 0 in use" \
            "USB:    xHCI controller at 0x0000000010000000 (ACPI) not used (no _CCA)" \
            "USB:    xHCI 1.0 at 0x0000000010000000 (ACPI), 8 ports, 64 slots; 2 of 2 devices set up" \
            "USB:    port 2, super speed: 46f4:0001, storage" \
            'Disk:   usb0: "QEMU QEMU HARDDISK", 64 MiB in 512-byte blocks, read-only' \
            "USB:    port 5, high speed: 0627:0001, keyboard" \
            "PCI:    00:01.0 1b36:000d USB, driver xhci, as ACPI" \
            'FS:     FAT32 volume "WYRMOS TEST" on usb0') # last: the run waits for it
        ;;
    vconsole)
        # virt only: a virtio console over PCI, as Apple's Virtualization framework
        # gives a virtual machine its serial port. Typed bytes come in through it
        # (QEMU reads them from a file) and must reach the shell; from the moment it is
        # found, everything the kernel writes must go out through it too.
        vcon_log="$LOG_DIR/vcon-$run.log"
        vcon_in="$LOG_DIR/vcon-$run.in"
        rm -f "$vcon_log"
        printf 'version\necho vcon-X\bok\n' > "$vcon_in"
        virt_pci_direct="-device virtio-blk-pci,drive=disk0,addr=0x2,disable-legacy=on
              -device virtio-serial-pci,addr=0x3 -device virtconsole,chardev=vc
              -chardev file,id=vc,path=$vcon_log,input-path=$vcon_in"
        expect=$(printf '%s\n' "$expect" | grep -vF -e "virtio: 32 slots" \
            -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x")
        # The boot report from before the console was found is replayed to it.
        vcon_expect=$(printf '%s\n' "$BANNER" "Board:  qemu-virt" \
            "Serial: virtio console at 00:03.0, also the console" \
            "PCI:    00:03.0 1af4:1003 other, driver virtio-console" \
            "$HELLO_BIN_LINE" "${SHELL_PROMPT}version" "$BANNER" "vcon-ok")
        expect=$(printf '%s\n' "$expect" "virtio: 32 slots, 0 in use" \
            "Disk:   virtio block device at 00:02.0, 131072 sectors (65536 KiB)" \
            "$vcon_expect") # last: the run waits for it
        ;;
    usbtablet)
        # as usbmouse with QEMU's USB tablet (UTM's pointer), which has no boot
        # protocol: the driver must read its report descriptor and place the pointer
        # where the tablet is (QEMU's range 0 to 32767 over the screen): the middle,
        # then the bottom left corner. virt: started without firmware, the test disk as
        # a USB stick, on its 1024x768 screen; pc: on the 1280x800 one. A last move to the
        # right side: the screen dump must show the arrow there (outline at its tip and
        # on its right edge, fill inside), and the background again where it was before:
        # the bottom left corner and, in the middle, a pixel of the gap between two
        # character cells that was inside the arrow.
        type_when="Self-test: pointer ready"
        pointer_steps="abs:16384,16384 click:left abs:0,32767 click:right abs:30000,24576"
        if [ "$board" = virt ]; then
            px=936 py=575 old_x=515 old_y=393 corner_y=767
        else
            px=1170 py=599 old_x=647 old_y=409 corner_y=799
        fi
        screen_pixels="$px,$py=000000 $((px + 1)),$((py + 5))=ffffff
            $((px + 5)),$((py + 10))=ffffff $((px + 11)),$((py + 11))=000000
            0,$corner_y=$CONSOLE_BG $old_x,$old_y=$CONSOLE_BG"
        if [ "$board" = virt ]; then
            make_args="$make_args KERNEL_TEST=pointer"
            build_dir="build/$board-test-pointer"
            virt_pci_direct="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
              -device usb-tablet,bus=xhci.0 -device usb-storage,bus=xhci.0,drive=disk0"
            expect=$(printf '%s\n' "$expect" | grep -vF -e "virtio: 32 slots" \
                -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x" \
                -e "131072 sectors (65536 KiB)" -e " on vda")
            expect=$(printf '%s\n' "$expect" "virtio: 32 slots, 0 in use" \
                "USB:    xHCI 1.0 at 00:01.0, 8 ports, 64 slots; 3 of 3 devices set up" \
                "USB:    port 3, super speed: 46f4:0001, storage" \
                "USB:    port 5, high speed: 0627:0001, keyboard" \
                "USB:    port 6, high speed: 0627:0001, tablet" \
                'FS:     FAT32 volume "WYRMOS TEST" on usb0' \
                "Self-test: pointer ready at 512,384" \
                "Self-test: pointer press 1 at 511,383, buttons 1" \
                "Self-test: pointer press 2 at 0,767, buttons 2" "Self-test: pointer done")
        else
        machine_opts=",i8042=off"
        make_args="$make_args KERNEL_TEST=pointer"
        build_dir="build/$board-test-pointer"
        pc_extra="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
              -device usb-tablet,bus=xhci.0"
        expect=$(printf '%s\n' "$expect" | grep -vF "PS/2 keyboard (i8042)")
        expect=$(printf '%s\n' "$expect" \
            "USB:    port 5, high speed: 0627:0001, USB 2.00, class 00/00/00, keyboard" \
            "USB:    port 6, high speed: 0627:0001, USB 2.00, class 00/00/00, tablet" \
            "Self-test: pointer ready at 640,400" \
            "Self-test: pointer press 1 at 639,399, buttons 1" \
            "Self-test: pointer press 2 at 0,799, buttons 2" "Self-test: pointer done")
        fi
        ;;
    sata)
        # virt only: started without firmware, an AHCI controller with an empty CD drive
        # on port 0 and the test disk on port 1 (the only disk): the CD must be skipped by
        # its signature, which the controller reports only once FIS receive is on, and
        # the disk mounted and HELLO.BIN started from it.
        virt_pci_direct="-device ich9-ahci,id=ahci -device ide-cd,bus=ahci.0
              -device ide-hd,drive=disk0,bus=ahci.1"
        expect=$(printf '%s\n' "$expect" | grep -vF -e "virtio: 32 slots" \
            -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x" \
            -e "131072 sectors (65536 KiB)" -e " on vda")
        expect=$(printf '%s\n' "$expect" "virtio: 32 slots, 0 in use" \
            'Disk:   ahci0: "QEMU HARDDISK", 64 MiB, read-only' \
            "PCI:    00:01.0 8086:2922 SATA (AHCI), driver ahci" \
            'FS:     FAT32 volume "WYRMOS TEST" on ahci0' \
            "Exec:   starting HELLO.BIN from ahci0" "$HELLO_BIN_LINE" \
            "Shell:  type help for the commands" "$SHELL_PROMPT") # last: waited for
        ;;
    usbkbd)
        if [ "$board" = virt ]; then
            # virt: started without firmware, with an xHCI controller holding a USB
            # keyboard and the test disk as a USB stick (the only disk): the kernel must
            # place the controller's BAR, set both up, mount the stick, and a typed line
            # must come back exactly through the keyboard's boot reports.
            type_when="Self-test: keyboard ready"
            type_text="$KEYS_TEXT\n"
            type_device=slow
            make_args="$make_args KERNEL_TEST=keyboard"
            build_dir="build/$board-test-keyboard"
            virt_pci_direct="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
              -device usb-storage,bus=xhci.0,drive=disk0"
            expect=$(printf '%s\n' "$expect" | grep -vF -e "virtio: 32 slots" \
                -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x" \
                -e "131072 sectors (65536 KiB)" -e " on vda")
            expect=$(printf '%s\n' "$expect" "virtio: 32 slots, 0 in use" \
                "USB:    xHCI 1.0 at 00:01.0, 8 ports, 64 slots; 2 of 2 devices set up" \
                "USB:    port 2, super speed: 46f4:0001, storage" \
                'Disk:   usb0: "QEMU QEMU HARDDISK", 64 MiB in 512-byte blocks, read-only' \
                "USB:    port 5, high speed: 0627:0001, keyboard" \
                "PCI:    00:01.0 1b36:000d USB, driver xhci" \
                'FS:     FAT32 volume "WYRMOS TEST" on usb0' \
                "Self-test: keyboard ready" "Self-test: keyboard got \"$KEYS_TEXT\" (0 dropped)")
        else
        # pc: the keyboard self-test kernel on a PC without PS/2 (QEMU's i8042=off)
        # and with two USB keyboards (high and full speed): a typed line must come back
        # exactly, through boot reports polled on the timer tick. QEMU sends keys to the
        # keyboard added last, the full-speed one; typed with pauses between changes so
        # no report is skipped.
        type_when="Self-test: keyboard ready"
        type_text="$KEYS_TEXT\n"
        type_device=slow
        machine_opts=",i8042=off"
        make_args="$make_args KERNEL_TEST=keyboard"
        build_dir="build/$board-test-keyboard"
        pc_extra="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0,id=usbkbd1
              -device usb-kbd,bus=xhci.0,usb_version=1,id=usbkbd2"
        expect=$(printf '%s\n' "$expect" | grep -vF "PS/2 keyboard (i8042)")
        expect=$(printf '%s\n' "$expect" \
            "USB:    port 5, high speed: 0627:0001, USB 2.00, class 00/00/00, keyboard" \
            "USB:    port 6, full speed: 0627:0001, USB 2.00, class 00/00/00, keyboard" \
            "Keys:   no PS/2 keyboard controller" \
            "Self-test: keyboard ready" "Self-test: keyboard got \"$KEYS_TEXT\" (0 dropped)")
        fi
        ;;
    virtkbd)
        # pc only: the keyboard self-test kernel on a PC without PS/2 (QEMU's i8042=off)
        # with a virtio tablet (an input device without letter keys, which must be left
        # alone) and a virtio keyboard over PCI: a typed line must come back exactly,
        # through the event queue polled on the timer tick.
        type_when="Self-test: keyboard ready"
        type_text="$KEYS_TEXT\n"
        machine_opts=",i8042=off"
        make_args="$make_args KERNEL_TEST=keyboard"
        build_dir="build/$board-test-keyboard"
        pc_extra="-device virtio-tablet-pci,addr=02.0 -device virtio-keyboard-pci,addr=03.0"
        expect=$(printf '%s\n' "$expect" | grep -vF "PS/2 keyboard (i8042)")
        expect=$(printf '%s\n' "$expect" \
            "PCI:    00:02.0 1af4:1052 other, driver virtio-input could not use it" \
            "PCI:    00:03.0 1af4:1052 other, driver virtio-input" \
            "Keys:   virtio input 00:02.0 not used (not a keyboard)" \
            "Keys:   virtio keyboard \"QEMU Virtio Keyboard\" at 00:03.0, polled" \
            "Keys:   no PS/2 keyboard controller" \
            "Self-test: keyboard ready" "Self-test: keyboard got \"$KEYS_TEXT\" (0 dropped)")
        ;;
    nvme)
        if [ "$board" = virt ]; then
            # virt: started without firmware, the test disk on an NVMe SSD as the only
            # disk: the kernel must place its BAR, take it over, mount it and start
            # HELLO.BIN from it.
            virt_pci_direct="-device nvme,serial=WYRMTEST,drive=disk0"
            expect=$(printf '%s\n' "$expect" | grep -vF -e "virtio: 32 slots" \
                -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x" \
                -e "131072 sectors (65536 KiB)" -e " on vda")
            expect=$(printf '%s\n' "$expect" "virtio: 32 slots, 0 in use" \
                "PCI:    set up without firmware: 0 bridge buses, memory window 0x0000000010000000, 751 MiB" \
                "PCI:    2 devices, configuration space at 0x0000004010000000, buses 0-255" \
                'Disk:   nvme0: "QEMU NVMe Ctrl", 64 MiB in namespace 1, 512-byte sectors, read-only' \
                "PCI:    00:01.0 1b36:0010 NVMe, driver nvme" \
                'FS:     FAT32 volume "WYRMOS TEST" on nvme0' \
                "Exec:   starting HELLO.BIN from nvme0" "$HELLO_BIN_LINE" \
                "Shell:  type help for the commands" "$SHELL_PROMPT") # last: waited for
        else
        # pc: an NVMe SSD (QEMU's nvme device) holding a copy of the boot disk image
        # (make BOARD=pc image) must be reset, identified and read: its GPT checked and the
        # FAT32 volume in its partition mounted. The copy must stay unchanged:
        # OVMF gets a variable store of its own (without one it keeps its variables in a
        # file on the EFI system partition, and it may boot from the SSD).
        # The disk self-test kernel also reads it directly: multi-page reads must equal
        # single-sector reads, and bad requests and writes must be refused.
        make_args="$make_args KERNEL_TEST=disk all image"
        build_dir="build/$board-test-disk"
        nvme_img="$LOG_DIR/nvme-$run.img"
        if [ -z "$OVMF_PAIR" ]; then
            echo "  FAIL    boot $run: no UEFI firmware with a separate variable store found"
            status=1
            continue
        fi
        mkdir -p "$LOG_DIR"
        cp "${OVMF_PAIR#*:}" "$LOG_DIR/vars-$run.fd"
        pc_firmware="-drive if=pflash,format=raw,readonly=on,file=${OVMF_PAIR%%:*}
              -drive if=pflash,format=raw,file=$LOG_DIR/vars-$run.fd"
        pc_extra="-drive if=none,format=raw,file=$nvme_img,id=nvm0
              -device nvme,serial=WYRMTEST,drive=nvm0"
        expect=$(printf '%s\n' "$expect" "1b36:0010 NVMe, driver nvme" \
            "Disk:   nvme0: \"QEMU NVMe Ctrl\", 64 MiB in namespace 1, 512-byte sectors, read-only" \
            "Part:   nvme0: GPT with 1 partition" \
            "FS:     FAT32 volume \"WYRM OS\" on nvme0p1" \
            "Self-test: NVMe nvme0 reads OK, bad requests and writes refused")
        fi
        ;;
    image | vhd)
        # pc only: OVMF must boot the loader from the GPT disk image (make BOARD=pc image),
        # as on a USB stick, instead of from the folder; the image must stay unchanged.
        # vhd: the same disk as the fixed-size VHD VirtualBox uses, read through QEMU's
        # VHD ("vpc") driver, which must find the footer and give the full 64 MiB (the
        # backup GPT is in the last sector).
        make_args="$make_args all image"
        pc_boot="$build_dir/wyrm-pc.img"
        if [ "$variant" = vhd ]; then
            pc_boot="$build_dir/wyrm-pc.vhd"
            pc_boot_fmt=vpc
        fi
        if [ -z "$OVMF_PAIR" ]; then
            echo "  FAIL    boot $run: no UEFI firmware with a separate variable store found"
            status=1
            continue
        fi
        mkdir -p "$LOG_DIR"
        cp "${OVMF_PAIR#*:}" "$LOG_DIR/vars-$run.fd"
        pc_firmware="-drive if=pflash,format=raw,readonly=on,file=${OVMF_PAIR%%:*}
              -drive if=pflash,format=raw,file=$LOG_DIR/vars-$run.fd"
        # The kernel must find the EFI system partition through the GPT, mount it and
        # start HELLO.BIN from it.
        expect=$(printf '%s\n' "$expect" "Part:   ahci0: GPT with 1 partition" \
            "FS:     FAT32 volume \"WYRM OS\" on ahci0p1" \
            "Boot:   volume \"WYRM OS\" on ahci0p1, the partition the loader was read from" \
            "Exec:   starting HELLO.BIN from ahci0p1" "$HELLO_BIN_LINE" \
            "Shell:  type help for the commands" "$SHELL_PROMPT")
        ;;
    uefi | uefiimage | uefidt | uefibad | uefigic3 | uefipci | uefiboot | uefihvf | uefisata)
        # virt only: the AArch64 UEFI loader on edk2; only uefidt starts the kernel.
        # (edk2's vendor string varies: "EDK II" from Homebrew, "Debian distribution of
        # EDK II".)
        make_args="BOARD=virt uefi"
        uefi_aa64=1
        # edk2 takes several seconds to start before the loader runs (6 to 8 of the 10
        # here, more on slower machines such as the CI's), as on the pc: allow longer
        timeout=$((timeout + 10))
        if [ "$variant" = uefihvf ]; then
            if [ "$(sysctl -n kern.hv_support 2>/dev/null)" != 1 ] ||
                ! $QEMU -accel help 2>/dev/null | grep -qx hvf; then
                echo "  SKIP    boot $run: no Apple hypervisor (hvf) on this host"
                continue
            fi
            virt_cpu="-accel hvf -cpu host"
        fi
        if [ "$variant" = uefiimage ] || [ "$variant" = uefiboot ] ||
            [ "$variant" = uefihvf ] || [ "$variant" = uefisata ]; then
            make_args="$make_args image"
            uefi_drive="build/virt/wyrm-arm64.img"
        fi
        boots=0
        if [ -z "$UEFI_FW_AA64" ]; then
            echo "  FAIL    boot $run: no UEFI firmware for AArch64 found"
            status=1
            continue
        fi
        tables="Tables: ACPI 0x"
        screen="Loader: screen 800x600 at 0x"
        [ "$variant" = uefibad ] || boots=1
        if [ "$variant" = uefidt ]; then
            machine_opts=",acpi=off"
            tables="Tables: ACPI none, device tree 0x"
        fi
        gicline="GIC:    v2, distributor at 0x0000000008000000, CPU interface at 0x0000000008010000, 1 CPU (MADT)"
        if [ "$variant" = uefigic3 ] || [ "$variant" = uefihvf ]; then
            machine_opts=",gic-version=3"
            gicline="GIC:    v3, distributor at 0x0000000008000000, redistributors at 0x00000000080a0000, 1 CPU (MADT)"
        fi
        expect=$(printf '%s\n' \
            "$(sed -n 's/^#define WYRM_NAME *"\(.*\)"/\1/p' include/version.h) UEFI loader" \
            "(AArch64)" "UEFI:   2." ", firmware " "EDK II" \
            " MiB free in the firmware's memory map" "$tables" "$screen")
        if [ "$variant" = uefibad ]; then
            # A copy of the ESP folder with the kernel changed (made below).
            refused=$LOG_DIR/esp-$run
            uefi_esp=$refused
            forbid="Loader: kernel \WYRM\KERNEL.ELF"
            expect=$(printf '%s\n' "$expect" \
                "Loader: the kernel's signature is not valid (refusing a changed kernel), halting")
        else
            expect=$(printf '%s\n' "$expect" \
                "Loader: kernel signature OK (SLH-DSA-SHAKE-256s, key " \
                'Loader: kernel \WYRM\KERNEL.ELF, ' \
                ", entry 0x0000000040080000")
            if [ "$variant" = uefidt ]; then
                expect=$(printf '%s\n' "$expect" \
                    "Loader: leaving UEFI, starting the kernel with the device tree" \
                    "$(common_expect virt | grep -vF -e "$(board_pages virt)" -e "Screen: " \
                        -e "Console: ")" \
                    "UEFI:   memory map from the loader, " " KiB kept for the firmware" \
                    "(4 KB each), from the UEFI memory map in " "$(random_expect virt)" \
                    "Screen: 800x600 from UEFI (GOP), 32-bit pixels at 0x" \
                    "Console: 66x30 characters on the screen" \
                    "$(first_program_expect virt)")
            else
                # ACPI only: the kernel finds its RAM in the UEFI memory map, its serial
                # port, GIC and timer in the ACPI tables and its virtio disk and keyboard
                # in the DSDT, and starts HELLO.BIN from that disk. The PCI Express
                # devices come from the MCFG's configuration space, with the device
                # behind the root port on the bus the firmware gave it; the ESP folder is
                # a virtio PCI disk at 00:01.0.
                virt_extra=$VIRT_PCI_DEVICES
                expect=$(printf '%s\n' "$expect" \
                    "PCI:    5 devices, configuration space at 0x0000004010000000, buses 0-255 (MCFG)" \
                    "PCI:    00:01.0 1af4:1001 storage, no driver" \
                    "PCI:    00:02.0 1b36:000c PCI bridge, needs no driver" \
                    "Random: 256 bits from virtio-rng at 00:03.0, keys allowed" \
                    "PCI:    00:03.0 1af4:1005 other, driver virtio-rng" \
                    "PCI:    01:00.0 1af4:1044 other, no driver" \
                    "Loader: leaving UEFI, starting the kernel with the ACPI tables" \
                    "$BANNER" "Board:  $(board_name virt)" "EL:     1" \
                    "DTB:    not passed by the loader" " MiB in " " regions, from the UEFI memory map" \
                    "UEFI:   memory map from the loader, " " KiB kept for the firmware" \
                    "(4 KB each), from the UEFI memory map in " "MMU:    on, caches on" \
                    "$(random_expect rpi4)" \
                    "ACPI:   revision 2, OEM BOCHS , " " tables: FACP APIC " " GTDT " " SPCR " \
                    "Serial: PL011 at 0x0000000009000000, GSI 33 (SPCR), the console; first written now, the report before it replayed" \
                    "$gicline" \
                    "Screen: 800x600 from UEFI (GOP), 32-bit pixels at 0x" \
                    "Console: 66x30 characters on the screen" "Hello from Wyrm OS!" \
                    "Timer:  100 Hz tick" " ms, ticking" "Timer:  EL1 physical timer on GSI 30, level, active high (GTDT)" \
                    "virtio: 32 slots, 2 in use (DSDT)" "Keys:   QEMU Virtio Keyboard at 0x" \
                    "Disk:   virtio block device at 0x" "131072 sectors (65536 KiB)" \
                    'FS:     FAT32 volume "WYRMOS TEST" on vda' "$(first_program_expect virt)")
                if [ "$variant" = uefipci ] || [ "$variant" = uefiboot ] ||
                    [ "$variant" = uefihvf ] || [ "$variant" = uefisata ]; then
                    # Only PCI devices: the disk and the keyboard as virtio over PCI,
                    # their registers in the 64-bit windows the firmware put above
                    # 512 GB, so the 48-bit address space must reach them.
                    virt_extra=
                    virt_pci_only=1
                    expect=$(printf '%s\n' "$expect" | grep -vF -e "PCI:    " \
                        -e "virtio: 32 slots" -e "Keys:   QEMU" -e "Disk:   virtio block device at 0x" \
                        -e "bits from virtio-rng")
                    expect=$(printf '%s\n' "$expect" \
                        "PCI:    4 devices, configuration space at 0x0000004010000000, buses 0-255 (MCFG)" \
                        "PCI:    2 memory windows: 0x0000000010000000 751 MiB 0x0000008000000000 524288 MiB" \
                        "MMU:    on, caches on, W^X, 48-bit identity map" \
                        "virtio: 32 slots, 0 in use (DSDT)" \
                        "Disk:   virtio block device at 00:01.0, 131072 sectors (65536 KiB)" \
                        'Keys:   virtio keyboard "QEMU Virtio Keyboard" at 00:02.0, polled' \
                        "PCI:    00:01.0 1af4:1042 storage, driver virtio-blk" \
                        "PCI:    00:02.0 1af4:1052 other, driver virtio-input" \
                        "PCI:    00:04.0 1af4:1001 storage, no driver" \
                        "$(first_program_expect virt)") # last: the run waits for it
                fi
                if [ "$variant" = uefiboot ] || [ "$variant" = uefihvf ]; then
                    # The disk image alone, at 00:01.0: its GPT partition is the volume.
                    # A virtio entropy device at 00:03.0 seeds the random generator, as
                    # the processor has no random number instruction.
                    virt_image_only=1
                    expect=$(printf '%s\n' "$expect" | grep -vF -e "PCI:    4 devices" \
                        -e "PCI:    00:04.0" -e 'FS:     FAT32 volume "WYRMOS TEST"' \
                        -e "Exec:   starting" -e "$HELLO_BIN_LINE" -e "Shell:  type help" \
                        -e "$SHELL_PROMPT")
                    expect=$(printf '%s\n' "$expect" \
                        "PCI:    4 devices, configuration space at 0x0000004010000000, buses 0-255 (MCFG)" \
                        "Random: 256 bits from virtio-rng at 00:03.0, keys allowed" \
                        "PCI:    00:03.0 1af4:1005 other, driver virtio-rng" \
                        "Loader: booted from GPT partition " "Part:   vda: GPT with 1 partition" \
                        'Boot:   volume "WYRM OS" on vdap1, the partition the loader was read from' \
                        "Exec:   starting HELLO.BIN from vdap1" "$HELLO_BIN_LINE" \
                        "Shell:  type help for the commands" "$SHELL_PROMPT")
                fi
                if [ "$variant" = uefisata ]; then
                    # As a Parallels Desktop virtual machine on an Apple Silicon Mac,
                    # which has no NVMe there (Parallels KB 128914): the disk image on
                    # SATA (AHCI), a USB keyboard and tablet, an entropy device. QEMU's
                    # edk2 has no SATA driver, so the loader comes from the ESP folder
                    # at 00:04.0; the kernel must find the image's GPT partition on the
                    # SATA disk and start HELLO.BIN from it.
                    virt_pci_only=
                    virt_sata=1
                    expect=$(printf '%s\n' "$expect" | grep -vF -e "PCI:    4 devices" \
                        -e "Disk:   virtio block device" -e "Keys:   virtio keyboard" \
                        -e "131072 sectors (65536 KiB)" \
                        -e "PCI:    00:01.0" -e "PCI:    00:02.0" \
                        -e 'FS:     FAT32 volume "WYRMOS TEST"' -e "Exec:   starting" \
                        -e "$HELLO_BIN_LINE" -e "Shell:  type help" -e "$SHELL_PROMPT")
                    expect=$(printf '%s\n' "$expect" \
                        "PCI:    5 devices, configuration space at 0x0000004010000000, buses 0-255 (MCFG)" \
                        'Disk:   ahci0: "QEMU HARDDISK", 64 MiB, read-only' \
                        "USB:    xHCI 1.0 at 00:02.0, 8 ports, 64 slots; 2 of 2 devices set up" \
                        "USB:    port 5, high speed: 0627:0001, keyboard" \
                        "USB:    port 6, high speed: 0627:0001, tablet" \
                        "Random: 256 bits from virtio-rng at 00:03.0, keys allowed" \
                        "PCI:    00:01.0 8086:2922 SATA (AHCI), driver ahci" \
                        "PCI:    00:02.0 1b36:000d USB, driver xhci" \
                        "PCI:    00:03.0 1af4:1005 other, driver virtio-rng" \
                        "Loader: not booted from a GPT partition" \
                        "Part:   ahci0: GPT with 1 partition" \
                        'FS:     FAT32 volume "WYRM OS" on ahci0p1' \
                        "Exec:   starting HELLO.BIN from ahci0p1" "$HELLO_BIN_LINE" \
                        "Shell:  type help for the commands" "$SHELL_PROMPT")
                fi
                if [ "$variant" = uefihvf ]; then
                    # The host's processor decides whether there is a random number
                    # instruction (RNDR), so the first seeding line is not checked; the
                    # virtio entropy device's line is.
                    expect=$(printf '%s\n' "$expect" | grep -vF "$(random_expect rpi4)")
                fi
            fi
        fi
        ;;
    badsig | nosig | otherkey)
        # pc only: the loader must stop before the kernel runs, on a copy of the ESP
        # folder made below; it says why on COM1 and halts. Only its own lines are
        # expected (no kernel boots: boots=0).
        refused=$LOG_DIR/esp-$run
        pc_boot="fat:rw:$refused"
        boots=0
        forbid="Loader: left UEFI"
        case "$variant" in
        nosig) why='Loader: no kernel signature \WYRM\KERNEL.SIG (refusing an unsigned kernel), halting' ;;
        *) why="Loader: the kernel's signature is not valid (refusing a changed kernel), halting" ;;
        esac
        expect=$(printf '%s\n' \
            "$(sed -n 's/^#define WYRM_NAME *"\(.*\)"/\1/p' include/version.h) UEFI loader" \
            "UEFI:   2." "$why")
        ;;
    fullhd)
        # pc only: a display whose own size is 1920x1080 (QEMU's VGA with that preferred
        # mode in its EDID), which OVMF starts in: the console must draw its text at
        # scale 3 (106x36 characters), and the screen check compares it with the host's
        # rendering at that size.
        pc_extra="-vga none -device VGA,xres=1920,yres=1080"
        expect=$(printf '%s\n' "$expect" | grep -vF "Console: 106x40 characters")
        expect=$(printf '%s\n' "$expect" "Screen: 1920x1080, 32-bit XRGB pixels at 0x" \
            "Console: 106x36 characters on the screen" "$(first_program_expect pc)")
        ;;
    basecpu)
        # pc only: QEMU's basic x86_64 CPU has NX but none of the newer protections.
        # Its hypervisor bit is cleared, as on a real PC: no hypervisor may be named.
        pc_cpu=qemu64,-hypervisor
        expect=$(printf '%s\n' "$expect" | grep -vF "$PC_VM_LINE")
        expect=$(printf '%s\n' "$expect" "VM:     no hypervisor reported" "NX on, SMEP unsupported, SMAP unsupported, UMIP unsupported" \
            "Random: no strong source, keys refused" "$(first_program_expect pc)")
        ;;
    el2)
        machine_opts=",virtualization=on"
        expect=$(printf '%s\n' "$expect" "$(random_expect "$board")" \
            "$(first_program_expect "$board")")
        ;;
    gic3)
        # virt only: a GICv3 machine, entered at EL2 (EL2 must let EL1 use the GICv3's
        # system registers); the normal boot must reach the shell with its devices'
        # interrupts on the GICv3.
        machine_opts=",gic-version=3,virtualization=on"
        expect=$(printf '%s\n' "$expect" \
            "GIC:    v3, distributor at 0x0000000008000000, this core's redistributor at 0x00000000080a0000" \
            "$(random_expect "$board")" "$(first_program_expect "$board")")
        ;;
    irqgic3)
        # virt only: the interrupt self-test (as irq) on a GICv3.
        machine_opts=",gic-version=3"
        make_args="$make_args KERNEL_TEST=irq"
        build_dir="build/$board-test-irq"
        expect=$(printf '%s\n' "$expect" "GIC:    v3, " "Self-test: IRQ 1 received and returned" \
            "has no handler; disabling it" "reported once and disabled")
        ;;
    fault)
        make_args="$make_args KERNEL_TEST=fault"
        build_dir="build/$board-test-fault"
        if [ "$board" = pc ]; then
            # CS 0x8 and SS 0x10 are our GDT's selectors, not the firmware's.
            expect=$(printf '%s\n' "$expect" \
                "*** Unexpected exception: #UD Invalid opcode (vector 6)" \
                "CS: 0x8 " "SS: 0x10" "*** System halted.")
        else
            expect=$(printf '%s\n' "$expect" \
                "*** Unexpected exception: Synchronous (current EL, SP_ELx)" \
                "EC=0x3c Breakpoint (BRK)" \
                "*** System halted.")
        fi
        ;;
    stack)
        # pc only: the report must come from the double fault's own stack.
        make_args="$make_args KERNEL_TEST=stack"
        build_dir="build/$board-test-stack"
        expect=$(printf '%s\n' "$expect" \
            "*** Unexpected exception: #DF Double fault (vector 8)" \
            "RSP:      0x8000000000000000" "*** System halted.")
        ;;
    ioapic)
        # pc only: the 8254's ISA IRQ 0 must arrive through the I/O APIC on the GSI the
        # MADT names (2 in QEMU), and stop once masked.
        make_args="$make_args KERNEL_TEST=ioapic"
        build_dir="build/$board-test-ioapic"
        expect=$(printf '%s\n' "$expect" \
            "Self-test: I/O APIC delivered ISA IRQ 0 on vector 50 and masked it")
        ;;
    guard)
        # pc only: a push into the page below the boot stack must fault (CR2 in that page)
        # and end in a double fault, since the page fault's frame cannot be pushed either.
        make_args="$make_args KERNEL_TEST=guard"
        build_dir="build/$board-test-guard"
        expect=$(printf '%s\n' "$expect" \
            "*** Unexpected exception: #DF Double fault (vector 8)" "*** System halted.")
        ;;
    smash)
        make_args="$make_args KERNEL_TEST=smash"
        build_dir="build/$board-test-smash"
        expect=$(printf '%s\n' "$expect" \
            "Self-test: overflowing a 16-byte stack buffer by 48 bytes" \
            "*** Stack smashing detected: a buffer overflow overwrote the stack canary" \
            "*** System halted.")
        ;;
    heapsmash)
        make_args="$make_args KERNEL_TEST=heapsmash"
        build_dir="build/$board-test-heapsmash"
        expect=$(printf '%s\n' "$expect" \
            "Self-test: overflowing a 48-byte heap block into its freed neighbour" \
            "*** Heap corrupted: free block 0x" "was overwritten" "*** System halted.")
        ;;
    kstack)
        make_args="$make_args KERNEL_TEST=kstack"
        build_dir="build/$board-test-kstack"
        expect=$(printf '%s\n' "$expect" \
            "Self-test: a thread recursing past the end of its stack" \
            "*** Kernel stack overflow: thread " "(deep) ran past the end of its stack" \
            "*** System halted.")
        ;;
    abort)
        make_args="$make_args KERNEL_TEST=abort"
        build_dir="build/$board-test-abort"
        expect=$(printf '%s\n' "$expect" \
            "*** Unexpected exception: Synchronous (current EL, SP_ELx)" \
            "EC=0x25 Data abort from current EL" \
            "FSC:      0x05 Translation fault, level 1" \
            "*** System halted.")
        ;;
    irq)
        make_args="$make_args KERNEL_TEST=irq"
        build_dir="build/$board-test-irq"
        # The test's interrupt: SGI 1 on the GIC, vector 64 (a self-IPI) on a PC.
        vec=1
        [ "$board" = pc ] && vec=64
        expect=$(printf '%s\n' "$expect" "Self-test: IRQ $vec received and returned" \
            "has no handler; disabling it" \
            "reported once and disabled")
        ;;
    timer)
        make_args="$make_args KERNEL_TEST=timer"
        build_dir="build/$board-test-timer"
        expect=$(printf '%s\n' "$expect" "Self-test: timer OK")
        ;;
    rodata)
        make_args="$make_args KERNEL_TEST=rodata"
        build_dir="build/$board-test-rodata"
        if [ "$board" = pc ]; then
            expect=$(printf '%s\n' "$expect" "#PF Page fault (vector 14)" \
                "protection violation, write, kernel mode" "*** System halted.")
        else
            expect=$(printf '%s\n' "$expect" \
                "EC=0x25 Data abort from current EL" \
                "FSC:      0x0f Permission fault, level 3" \
                "*** System halted.")
        fi
        ;;
    nx)
        make_args="$make_args KERNEL_TEST=nx"
        build_dir="build/$board-test-nx"
        if [ "$board" = pc ]; then
            expect=$(printf '%s\n' "$expect" "#PF Page fault (vector 14)" \
                "protection violation, instruction fetch, kernel mode" "*** System halted.")
        else
            expect=$(printf '%s\n' "$expect" \
                "EC=0x21 Instruction abort from current EL" \
                "FSC:      0x0f Permission fault, level 3" \
                "*** System halted.")
        fi
        ;;
    null)
        make_args="$make_args KERNEL_TEST=null"
        build_dir="build/$board-test-null"
        if [ "$board" = pc ]; then
            expect=$(printf '%s\n' "$expect" "#PF Page fault (vector 14)" \
                "page not present, read, kernel mode" "*** System halted.")
        else
            expect=$(printf '%s\n' "$expect" \
                "EC=0x25 Data abort from current EL" \
                "Translation fault" \
                "*** System halted.")
        fi
        ;;
    thread)
        make_args="$make_args KERNEL_TEST=thread"
        build_dir="build/$board-test-thread"
        expect=$(printf '%s\n' "$expect" "Self-test: threads OK (order ABCABCABC")
        ;;
    sched)
        make_args="$make_args KERNEL_TEST=sched"
        build_dir="build/$board-test-sched"
        expect=$(printf '%s\n' "$expect" "Self-test: preemptive scheduler OK")
        ;;
    user)
        make_args="$make_args KERNEL_TEST=user"
        build_dir="build/$board-test-user"
        if [ "$board" = pc ]; then
            # Ring 3: writes to code and reads of the kernel fault; cli is privileged.
            expect=$(printf '%s\n' "$expect" "User:   programs allowed:" \
                "[user] hello from ring 3" "(bad) killed: Page fault" \
                "(peek) killed: Page fault at pc 0x0000004000000007, address 0x0000000000200000" \
                "(priv) killed: General protection")
        else
            expect=$(printf '%s\n' "$expect" "[user] hello from EL0" \
                "(bad) killed: Permission fault, level 3" \
                "(peek) killed: Permission fault, level 3" "(priv) killed: Unknown reason")
        fi
        expect=$(printf '%s\n' "$expect" "[user] bad pointer refused" \
            "[user] unknown call refused" "[user] stack works" \
            "[user] control bytes ?[2J? filtered" \
            "[user] twin kept its own memory" \
            "[user] holding the console permission only" \
            "(perm) denied console" \
            "[user] server answered every request" \
            "[user] client got every reply" \
            "[user] send to an ended program failed" \
            "[user] read HELLO.TXT in pieces" "[user] bad file calls refused" \
            "[user] listed the root directory" \
            "[user] open file limit enforced" "(files) denied files" \
            "[user] files closed to it after dropping the permission")
        # The key store: only with a strong random generator (rpi4 has none yet).
        if [ "$board" = rpi4 ]; then
            expect=$(printf '%s\n' "$expect" \
                "[user] no keys yet: the random generator is not strong")
        else
            expect=$(printf '%s\n' "$expect" "[user] key sealed and opened its data" \
                "[user] changed sealed data refused" \
                "[user] other handles and bad buffers refused" \
                "[user] destroyed key refused" "[user] key limit per program enforced")
        fi
        # Last: the run ends as soon as the last expected line appears.
        expect=$(printf '%s\n' "$expect" "Self-test: user mode OK")
        ;;
    shell)
        # The normal kernel: commands typed at its shell must give these answers.
        type_when="$SHELL_PROMPT"
        type_text="$SHELL_INPUT"
        # (ls also lists HELLO.BIN with its size: added once it is built, below.)
        expect=$(printf '%s\n' "$expect" "$(first_program_expect "$board")" \
            "${SHELL_PROMPT}version" "$BANNER" \
            "$(ls_line CONTROL.TXT)" "$(ls_line HELLO.TXT)" "$(ls_line NOTES.TXT)" "4 files" \
            "Hello from the Wyrm OS test disk!" \
            "A file with terminal control bytes: ?[2J? must reach the screen as ?[2J?." \
            "[HELLO.BIN exited with code 42]" "Hi there" \
            "${SHELL_PROMPT}clear" "screen cleared")
        # clear: the screen then holds only what came after it, from its top row (the
        # echo joins its words with one space, so "screen cleared" is its output, not
        # the typed line)
        screen_lines="${SHELL_PROMPT}echo screen  cleared|screen cleared"
        # typing takes a moment per key (tests/send_keys.py): more time for the input
        timeout=$((timeout + 10))
        ;;
    desktop)
        # desktop at the shell: the console moves into a window (frame at 20,40, 800
        # wide, 20 pixels from the bottom), its text still answering; the screen dump
        # must show the desktop above, beside and below it, the frame line, the close
        # button, the title bar and the console's background in the content area. After
        # clear the window's first rows are known: "wyrm> echo in a window", then "in a
        # window": a set and an unset pixel of the first glyph of each (content at 21,72,
        # cells 12x20, glyph pixels 2x2 from the cell's third row) must be there, so
        # text typed after the switch is drawn in the window.
        type_when="$SHELL_PROMPT"
        type_text='desktop\nclear\necho in a window\n'
        sw=$SCREEN_W sh_=$SCREEN_H chars=66x33
        [ "$board" = pc ] && sw=1280 sh_=800 chars=66x35
        expect=$(printf '%s\n' "$expect" "$(first_program_expect "$board")" \
            "${SHELL_PROMPT}desktop" "Desktop: the console is in a window, $chars characters" \
            "${SHELL_PROMPT}echo in a window" "in a window")
        screen_pixels="5,5=5b7fa6 $((sw / 2)),$((sh_ - 8))=5b7fa6 $((sw - 6)),400=5b7fa6
            $((sw / 2)),40=c4c4ce 38,56=e5484d 150,50=f4f4f7
            $((sw / 2)),$((sh_ - 28))=$CONSOLE_BG 21,78=d0d0d0 23,78=$CONSOLE_BG
            25,94=d0d0d0 21,94=$CONSOLE_BG"
        timeout=$((timeout + 5))
        ;;
    windows)
        # pc only: the normal kernel with a USB tablet and keyboard. desktop, then about
        # opens the About window (at 840,80, 420x180) with the focus: a line typed then
        # must not reach the shell. The tablet drags About by its title bar 140 left and
        # 320 down (to 700,400) and clicks the console's window, which takes the focus
        # back and comes on top: the next line reaches the shell. The screen dump must
        # show About at its new place (frame line, title bar, content) partly under the
        # console's window, and the desktop where About was. Tablet positions are
        # chosen so the kernel's scaling lands on exact pixels.
        type_when="$SHELL_PROMPT"
        pointer_steps="key:desktop%0a wait:2 key:about%0a wait:1 key:echo%20lost%0a wait:1
            abs:29206,3937 down:left abs:27500,10000 abs:25620,17061 up:left wait:1
            abs:2562,8203 click:left wait:1 key:echo%20focus%20back%0a"
        pc_extra="-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0
              -device usb-tablet,bus=xhci.0"
        forbid="lost"
        expect=$(printf '%s\n' "$expect" "$(first_program_expect pc)" \
            "${SHELL_PROMPT}desktop" "Desktop: the console is in a window, 66x35 characters" \
            "${SHELL_PROMPT}about" "${SHELL_PROMPT}echo focus back" "focus back")
        screen_pixels="1000,405=f4f4f7 1000,400=c4c4ce 1000,552=ffffff 1000,150=5b7fa6
            816,500=$CONSOLE_BG"
        timeout=$((timeout + 15))
        ;;
    poweroff)
        # pc only: poweroff at the shell must switch the machine off through ACPI (the
        # FADT's PM1 control block and the DSDT's \_S5): QEMU then exits by itself.
        type_when="$SHELL_PROMPT"
        type_text='poweroff\n'
        must_exit=1
        expect=$(printf '%s\n' "$expect" \
            "Power:  off by PM1 control at port 0x604 (S5 type 0/0); restart by the reset register (port 0xcf9, value 0xf)" \
            "${SHELL_PROMPT}poweroff" "Switching off")
        ;;
    reboot)
        # pc only: reboot at the shell must restart through the FADT's reset register,
        # without the fallbacks: the machine boots a second time.
        type_when="$SHELL_PROMPT"
        type_text='reboot\n'
        forbid="Restart: trying"
        expect=$(printf '%s\n' "$expect" "${SHELL_PROMPT}reboot" "Restarting")
        boots=2
        ;;
    keyboard)
        type_when="Self-test: keyboard ready"
        type_text="$KEYS_TEXT\n"
        make_args="$make_args KERNEL_TEST=keyboard"
        build_dir="build/$board-test-keyboard"
        expect=$(printf '%s\n' "$expect" "Self-test: keyboard ready" \
            "Self-test: keyboard got \"$KEYS_TEXT\" (0 dropped)")
        ;;
    disk)
        make_args="$make_args KERNEL_TEST=disk"
        build_dir="build/$board-test-disk"
        if [ "$board" = pc ]; then
            # Read-only AHCI: reads checked, bad requests and writes refused, files whole.
            expect=$(printf '%s\n' "$expect" \
                "Self-test: AHCI reads OK, bad requests and writes refused" \
                "Self-test: read $(disk_file HELLO.TXT) from ahci1" \
                "Self-test: read $(disk_file NOTES.TXT) from ahci1" "Self-test: AHCI disk OK" \
                "$HELLO_BIN_LINE" "(hello.bin) denied console" \
                "Self-test: exec OK (HELLO.BIN loaded from ahci1 ran twice, exit code 42)")
        else
        expect=$(printf '%s\n' "$expect" "Self-test: disk OK" \
            "Self-test: FAT32 OK (volume \"WYRMOS TEST\", $(disk_file HELLO.TXT), $(disk_file NOTES.TXT))" \
            "$HELLO_BIN_LINE" "(hello.bin) denied console" \
            "Self-test: exec OK (HELLO.BIN loaded from $(board_disk "$board") ran twice, exit code 42)")
        fi
        ;;
    heap)
        make_args="$make_args KERNEL_TEST=heap"
        build_dir="build/$board-test-heap"
        expect=$(printf '%s\n' "$expect" "Self-test: heap OK" "freed memory wiped)")
        ;;
    pmm)
        make_args="$make_args KERNEL_TEST=pmm"
        build_dir="build/$board-test-pmm"
        expect=$(printf '%s\n' "$expect" "Self-test: page allocator OK")
        ;;
    *)
        echo "  FAIL    boot $run: unknown variant '$variant'"
        status=1
        continue
        ;;
    esac

    # Raw images: QEMU follows the arm64 boot protocol and passes the Device Tree in x0.
    case "$board" in
    virt)
        if [ -n "$virt_pci_direct" ]; then
            # virt-pci, virt-nvme: no firmware, only PCI devices ($virt_pci_direct).
            qemu_args="-M virt$machine_opts -cpu cortex-a72 -m 1G -nic none -kernel $build_dir/kernel8.img
              -drive if=none,format=raw,file=$build_dir/disk.img,id=disk0
              $virt_pci_direct -device ramfb"
        elif [ -n "$virt_image_only" ]; then
            # virt-uefiboot, virt-uefihvf: the disk image as the only disk.
            qemu_args="-M virt$machine_opts $virt_cpu -m 1G -nic none
              -drive if=pflash,format=raw,readonly=on,file=$UEFI_FW_AA64
              -drive if=none,format=raw,file=$uefi_drive,id=boot
              -device virtio-blk-pci,drive=boot,addr=0x1,disable-legacy=on,bootindex=0
              -device virtio-keyboard-pci,addr=0x2 -device virtio-rng-pci,addr=0x3
              -device ramfb"
        elif [ -n "$virt_sata" ]; then
            # virt-uefisata: the disk image on SATA, the loader from the ESP folder.
            qemu_args="-M virt$machine_opts $virt_cpu -m 1G -nic none
              -drive if=pflash,format=raw,readonly=on,file=$UEFI_FW_AA64
              -drive if=none,format=raw,file=$uefi_drive,id=boot
              -device ich9-ahci,id=ahci,addr=0x1 -device ide-hd,drive=boot,bus=ahci.0
              -drive if=none,format=raw,file=fat:rw:$uefi_esp,id=esp
              -device virtio-blk-pci,drive=esp,addr=0x4,bootindex=0
              -device qemu-xhci,addr=0x2 -device usb-kbd -device usb-tablet
              -device virtio-rng-pci,addr=0x3 -device ramfb"
        elif [ -n "$virt_pci_only" ]; then
            # virt-uefipci: the ESP folder, the test disk and the keyboard over PCI.
            qemu_args="-M virt$machine_opts $virt_cpu -m 1G -nic none
              -drive if=pflash,format=raw,readonly=on,file=$UEFI_FW_AA64
              -drive if=none,format=raw,file=${uefi_drive:-fat:rw:$uefi_esp},id=esp
              -device virtio-blk-pci,drive=esp,addr=0x4,bootindex=0
              -drive if=none,format=raw,file=build/virt/disk.img,id=disk0
              -device virtio-blk-pci,drive=disk0,addr=0x1,disable-legacy=on
              -device virtio-keyboard-pci,addr=0x2 -device ramfb"
        elif [ -n "$uefi_aa64" ]; then
            # The kernel's devices too, as the plain virt run (uefidt starts the kernel).
            qemu_args="-M virt$machine_opts -cpu cortex-a72 -m 1G -nic none
              -drive if=pflash,format=raw,readonly=on,file=$UEFI_FW_AA64
              -drive format=raw,file=${uefi_drive:-fat:rw:$uefi_esp}
              -global virtio-mmio.force-legacy=false
              -drive if=none,format=raw,file=build/virt/disk.img,id=disk0
              -device virtio-blk-device,drive=disk0 -device ramfb
              -device virtio-keyboard-device $virt_extra"
        else
            qemu_args="-M virt$machine_opts -cpu cortex-a72 -m 1G -nic none -kernel $build_dir/kernel8.img
              -global virtio-mmio.force-legacy=false
              -drive if=none,format=raw,file=$build_dir/disk.img,id=disk0
              -device virtio-blk-device,drive=disk0 -device ramfb
              -device virtio-keyboard-device $virt_extra"
        fi ;;
    rpi4) qemu_args="-M raspi4b$machine_opts -kernel $build_dir/kernel8.img -dtb $build_dir/qemu.dtb
              -drive if=sd,format=raw,file=$build_dir/disk.img" ;;
    pc)
        # OVMF boots the loader from the EFI system partition folder (board/pc/pc.mk), or
        # from the disk image.
        qemu_cmd=$QEMU_X86
        pc_boot=${pc_boot:-fat:rw:$build_dir/esp}
        qemu_args="-M q35$machine_opts -cpu $pc_cpu -m 1G -nic none $pc_firmware
              -drive format=$pc_boot_fmt,file=$pc_boot
              -drive if=none,format=raw,file=$build_dir/disk.img,id=disk1
              -device ide-hd,drive=disk1,bus=ide.1 $pc_extra" ;;
    *)
        echo "  FAIL    boot $run: unknown board '$board'"
        status=1
        continue
        ;;
    esac

    log="$LOG_DIR/boot-$run.log"
    : > "$log"

    # shellcheck disable=SC2086 # make_args holds several words on purpose
    if ! $MAKE -s $make_args > "$LOG_DIR/build-$run.log" 2>&1; then
        echo "  FAIL    boot $run: build failed (see $LOG_DIR/build-$run.log)"
        status=1
        continue
    fi
    if [ -n "$refused" ]; then
        rm -rf "$refused"
        if [ -n "$uefi_aa64" ]; then
            cp -R "build/virt/uefi/esp" "$refused"
        else
            cp -R "$build_dir/esp" "$refused"
        fi
        case "$variant" in
        badsig | uefibad)
            # One bit in the middle of the code: the file still parses as an ELF, so
            # only the signature check can catch it.
            $PYTHON -c 'import sys; f = open(sys.argv[1], "r+b"); n = f.seek(0, 2) // 2
f.seek(n); b = f.read(1); f.seek(n); f.write(bytes([b[0] ^ 1]))' "$refused/WYRM/KERNEL.ELF" ;;
        nosig) rm "$refused/WYRM/KERNEL.SIG" ;;
        otherkey)
            rm -f "$LOG_DIR/other.pub" "$LOG_DIR/other.key" "$refused/WYRM/KERNEL.SIG"
            build/host/slhsign keygen "$LOG_DIR/other.pub" "$LOG_DIR/other.key" &&
                build/host/slhsign sign "$LOG_DIR/other.key" "$refused/WYRM/KERNEL.ELF" \
                    "$refused/WYRM/KERNEL.SIG" ;;
        esac
    fi
    if [ "$variant" = shell ]; then
        expect=$(printf '%s\n' "$expect" \
            "$(printf '%8s  HELLO.BIN' "$(wc -c < "$build_dir/user/HELLO.BIN" | tr -d ' ')")" \
            "bogus: unknown command or wrong arguments (try help)")
    fi

    # shellcheck disable=SC2086 # qemu_args holds several words on purpose
    # QMP socket for screen dumps; a short relative path (Unix socket paths are limited).
    qmp="$LOG_DIR/qmp-$run.sock"
    rm -f "$qmp"
    # pc: the AHCI driver is read-only, so the test disk must come back unchanged.
    disk_sum=
    [ "$board" = pc ] && [ -f "$build_dir/disk.img" ] && disk_sum=$(cksum < "$build_dir/disk.img")
    image_sum=
    case "$variant" in image | vhd) image_sum=$(cksum < "$pc_boot") ;; esac
    [ -n "$uefi_drive" ] && image_sum=$(cksum < "$uefi_drive")
    nvme_sum=
    stick_sum=
    if [ "$variant" = usbstick ]; then
        cp "$build_dir/disk.img" "$stick_img"
        cp "$build_dir/wyrm-pc.img" "$stick2_img"
        stick_sum=$(cat "$stick_img" "$stick2_img" | head -c 134217728 | cksum)
    elif [ "$variant" = virtio ]; then
        cp "$build_dir/disk.img" "$stick_img"
        cp "$build_dir/disk.img" "$stick2_img"
        $PYTHON -c 'import sys; open(sys.argv[1], "r+b").truncate(3 << 40)' "$stick2_img"
        stick_sum=$(cat "$stick_img" "$stick2_img" | head -c 134217728 | cksum)
    elif [ "$variant" = usbboot ]; then
        cp "$build_dir/wyrm-pc.img" "$stick_img"
        cp "$build_dir/wyrm-pc.img" "$nvme_img"
        $PYTHON tests/set_part_guid.py "$nvme_img" 0123456789abcdef0123456789abcdef
        stick2_img=$nvme_img
        stick_sum=$(cat "$stick_img" "$stick2_img" | head -c 134217728 | cksum)
    fi
    if [ "$variant" = nvme ] && [ "$board" = pc ]; then
        cp "$build_dir/wyrm-pc.img" "$nvme_img"
        nvme_sum=$(cksum < "$nvme_img")
    fi
    $qemu_cmd $qemu_args -display none -monitor none -serial "file:$log" \
        -qmp "unix:$qmp,server=on,wait=off" 2> "$LOG_DIR/qemu-$run.err" &
    pid=$!

    last=$(printf '%s\n' "$expect" | tail -n 1)
    waited=0
    typed=
    while [ "$waited" -lt "$timeout" ] && { ! grep -qF -- "$last" "$log" ||
        [ "$(grep -cF -- "$BANNER" "$log")" -lt "${boots:-1}" ]; }; do
        # Runs that read the keyboard: type their input once the kernel is ready for it.
        if [ -n "$type_when" ] && [ -z "$typed" ] && grep -qF -- "$type_when" "$log"; then
            typed=1
            if [ -n "$pointer_steps" ]; then
                # shellcheck disable=SC2086 # pointer_steps holds several steps on purpose
                $PYTHON tests/send_pointer.py "$qmp" $pointer_steps > "$LOG_DIR/keys-$run.log" 2>&1 ||
                    echo "  NOTE    boot $run: the mouse failed (see $LOG_DIR/keys-$run.log)"
            else
                # shellcheck disable=SC2086 # type_device is empty or one word
                $PYTHON tests/send_keys.py "$qmp" "$type_text" $type_device > "$LOG_DIR/keys-$run.log" 2>&1 ||
                    echo "  NOTE    boot $run: typing failed (see $LOG_DIR/keys-$run.log)"
            fi
        fi
        sleep 1
        waited=$((waited + 1))
    done

    check_screen
    # Runs that switch the machine off: QEMU must exit by itself, soon.
    still_running=
    if [ -n "$must_exit" ]; then
        n=0
        while kill -0 "$pid" 2>/dev/null && [ "$n" -lt 10 ]; do
            sleep 1
            n=$((n + 1))
        done
        kill -0 "$pid" 2>/dev/null && still_running=1
    fi
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null

    missing=$(printf '%s\n' "$expect" | while IFS= read -r line; do
        grep -qF -- "$line" "$log" || echo "$line"
    done)
    # A fault report must name the exact address the self-test touched.
    case "$variant" in abort | rodata | nx | null) check_far=1 ;; *) check_far= ;; esac
    [ "$variant" = guard ] && check_far=1
    if [ -n "$check_far" ]; then
        addr=$(tr -d '\r' < "$log" | sed -n 's/^Self-test: .* at \(0x[0-9a-f]*\)$/\1/p' | head -n 1)
        far="FAR_EL1:  $addr"
        # pc: CR2 holds the address; for guard, any address in the guard page.
        [ "$board" = pc ] && far="CR2:      $addr"
        [ "$variant" = guard ] && far="CR2:      $(printf '%s' "$addr" | cut -c1-15)"
        if [ -z "$addr" ] || ! grep -qF -- "$far" "$log"; then
            missing=$(printf '%s\n' "$missing" "the fault address equal to the address the self-test touched")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
    fi
    # The sectors the disk self-test wrote must be at the end of the image file itself,
    # not just read back the same (which a wrong address would also do): byte o of
    # sector s holds (s * 31 + o * 7 + 1) mod 256, as in kernel/selftest.c.
    if [ -n "$disk_sum" ] && [ "$(cksum < "$build_dir/disk.img")" != "$disk_sum" ]; then
        missing=$(printf '%s\n' "$missing" "$build_dir/disk.img unchanged (the PC disk driver is read-only)")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    if [ -n "$image_sum" ] && [ "$(cksum < "${uefi_drive:-$pc_boot}")" != "$image_sum" ]; then
        missing=$(printf '%s\n' "$missing" "${uefi_drive:-$pc_boot} unchanged (nothing writes the boot disk)")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    if [ -n "$vcon_expect" ]; then
        vcon_missing=$(printf '%s\n' "$vcon_expect" | while IFS= read -r line; do
            grep -qF -- "$line" "$vcon_log" 2>/dev/null || echo "$line (on the virtio console)"
        done)
        if [ -n "$vcon_missing" ]; then
            missing=$(printf '%s\n' "$missing" "$vcon_missing")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
    fi
    if [ -n "$nvme_sum" ] && [ "$(cksum < "$nvme_img")" != "$nvme_sum" ]; then
        missing=$(printf '%s\n' "$missing" "$nvme_img unchanged (the NVMe driver is read-only)")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    # (the first 128 MiB: the 3 TiB sparse disk of the virtio run is not read whole)
    if [ -n "$stick_sum" ] && [ "$(cat "$stick_img" "$stick2_img" | head -c 134217728 | cksum)" != "$stick_sum" ]; then
        missing=$(printf '%s\n' "$missing" "$stick_img and $stick2_img unchanged (these disks are only read)")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    if [ "$variant" = disk ] && [ "$board" != pc ] && ! tail -c 1536 "$build_dir/disk.img" | od -An -v -tu1 |
        awk -v first=$(($(wc -c < "$build_dir/disk.img") / 512 - 3)) \
            '{ for (i = 1; i <= NF; i++) { s = first + int(n / 512); o = n % 512;
                   if ($i != (s * 31 + o * 7 + 1) % 256) bad = 1; n++ } }
             END { exit (bad || n != 1536) }'; then
        missing=$(printf '%s\n' "$missing" "the written sectors at the end of $build_dir/disk.img")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    # pc: the kernel must see nearly all of QEMU's 1 GiB as usable (the firmware keeps a
    # few MiB), so a memory map turned into the wrong region types cannot pass.
    if [ "$board" = pc ] && [ -z "$refused" ]; then
        mib=$(tr -d '\r' < "$log" | sed -n 's/^RAM: *\([0-9]*\) MiB usable in .*/\1/p' | head -n 1)
        if [ -z "$mib" ] || [ "$mib" -lt 900 ] || [ "$mib" -gt 1024 ]; then
            missing=$(printf '%s\n' "$missing" "900-1024 MiB usable RAM (got ${mib:-none})")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
        # ...and the page allocator must get nearly all of it (900 MiB = 230400 pages).
        pages=$(tr -d '\r' < "$log" | sed -n 's/^Pages: *\([0-9]*\) free of .*/\1/p' | head -n 1)
        if [ -z "$pages" ] || [ "$pages" -lt 230400 ] || [ "$pages" -gt 262144 ]; then
            missing=$(printf '%s\n' "$missing" "230400-262144 free pages (got ${pages:-none})")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
    fi
    # virt-uefidt: the kernel must be handed the device tree the loader found.
    if [ "$run" = virt-uefidt ]; then
        dt=$(tr -d '\r' < "$log" | sed -n 's/.*device tree \(0x[0-9a-f]*\).*/\1/p' | head -n 1)
        kdt=$(tr -d '\r' < "$log" | sed -n 's/^DTB: *\(0x[0-9a-f]*\).*/\1/p' | head -n 1)
        if [ -z "$dt" ] || [ "$dt" != "$kdt" ]; then
            missing=$(printf '%s\n' "$missing" "the kernel's DTB at the loader's device tree (${dt:-none}, got ${kdt:-none})")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
    fi
    if [ "$run" = virt-uefidt ] || [ "$run" = virt-uefi ] || [ "$run" = virt-uefigic3 ] ||
        [ "$run" = virt-uefipci ] || [ "$run" = virt-uefiimage ] || [ "$run" = virt-uefihvf ] ||
        [ "$run" = virt-uefiboot ] || [ "$run" = virt-uefisata ]; then
        # ...and the UEFI memory map: the firmware's runtime memory kept, and nearly all
        # of the RAM free (900 MiB = 230400 pages).
        kept=$(tr -d '\r' < "$log" | sed -n 's/.* \([0-9]*\) KiB kept for the firmware.*/\1/p' | head -n 1)
        if [ -z "$kept" ] || [ "$kept" -eq 0 ]; then
            missing=$(printf '%s\n' "$missing" "memory kept for the firmware (got ${kept:-none} KiB)")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
        pages=$(tr -d '\r' < "$log" | sed -n 's/^Pages: *\([0-9]*\) free of .*/\1/p' | head -n 1)
        if [ -z "$pages" ] || [ "$pages" -lt 230400 ] || [ "$pages" -gt 262144 ]; then
            missing=$(printf '%s\n' "$missing" "230400-262144 free pages (got ${pages:-none})")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
    fi
    # virt-uefi: the firmware's map must show nearly all of QEMU's 1 GiB free.
    if [ -n "$uefi_aa64" ]; then
        mib=$(tr -d '\r' < "$log" | sed -n 's/.*Memory: \([0-9]*\) MiB free.*/\1/p' | head -n 1)
        if [ -z "$mib" ] || [ "$mib" -lt 900 ] || [ "$mib" -gt 1024 ]; then
            missing=$(printf '%s\n' "$missing" "900-1024 MiB free in the UEFI memory map (got ${mib:-none})")
            missing=${missing#"${missing%%[![:space:]]*}"}
        fi
    fi
    if [ -n "$still_running" ]; then
        missing=$(printf '%s\n' "$missing" "QEMU stopped by the machine switching itself off")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    if [ "$(grep -cF -- "$BANNER" "$log")" -lt "${boots:-1}" ]; then
        missing=$(printf '%s\n' "$missing" "${boots:-1} boot(s) (the banner ${boots:-1} times)")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    if [ -n "$forbid" ] && grep -qF -- "$forbid" "$log"; then
        missing=$(printf '%s\n' "$missing" "no line with \"$forbid\"")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    if [ -n "$screen_bad" ]; then
        missing=$(printf '%s\n' "$missing" "the boot messages on screen: $screen_bad")
        missing=${missing#"${missing%%[![:space:]]*}"}
    fi
    if [ -z "$missing" ]; then
        echo "  PASS    boot $run"
    else
        echo "  FAIL    boot $run: missing within ${timeout}s:"
        printf '%s\n' "$missing" | sed 's/^/          - /'
        echo "          console output:"
        sed 's/^/          | /' "$log"
        status=1
    fi
done

exit $status
