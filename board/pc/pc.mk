# Project: OS-001
# Date: 2026-12-01
# Authors: kwan, oda, sokpheng001
#
# Build rules for BOARD=pc (x86_64 PCs with UEFI), included by the top-level Makefile.
# The UEFI loader is a PE32+ application built with clang (x86_64 Windows/COFF target,
# the UEFI calling convention) and linked with lld-link. It is placed in a folder laid
# out like an EFI system partition, which QEMU serves as a FAT disk to OVMF firmware.

CLANG	 ?= clang
LLD_LINK ?= lld-link
LD_LLD	 ?= ld.lld
QEMU_X86 ?= qemu-system-x86_64

# UEFI firmware for QEMU (OVMF, from EDK II): Homebrew's QEMU ships it; on Debian it is
# in the qemu-system-data or ovmf package.
OVMF ?= $(firstword $(wildcard /opt/homebrew/share/qemu/edk2-x86_64-code.fd \
	/usr/local/share/qemu/edk2-x86_64-code.fd /usr/share/qemu/edk2-x86_64-code.fd \
	/usr/share/ovmf/OVMF.fd /usr/share/OVMF/OVMF.fd))

# Self-test kernels (arch/x86_64/start.c) build into their own directory.
PC_KERNEL_TESTS := fault stack pmm rodata nx null guard irq timer ioapic keyboard pointer smash \
		   heapsmash kstack disk user
BUILD_DIR := build/pc
ifneq ($(KERNEL_TEST),)
ifeq ($(filter $(KERNEL_TEST),$(PC_KERNEL_TESTS)),)
$(error KERNEL_TEST=$(KERNEL_TEST) is not supported on BOARD=pc (only: $(PC_KERNEL_TESTS)))
endif
BUILD_DIR := build/pc-test-$(KERNEL_TEST)
TEST_CFLAGS := -DKERNEL_SELFTEST -DKERNEL_TEST_$(shell echo '$(KERNEL_TEST)' | tr 'a-z-' 'A-Z_')
endif
ESP	  := $(BUILD_DIR)/esp
LOADER	  := $(ESP)/EFI/BOOT/BOOTX64.EFI

KERNEL	  := $(ESP)/OS001/KERNEL.ELF
KERNEL_SIG := $(ESP)/OS001/KERNEL.SIG
ELF	  := $(BUILD_DIR)/os001.elf

# Kernel signatures (include/kernel_sig.h): the build signs KERNEL.ELF with SIGN_KEY's
# secret key (SIGN_KEY.key) and builds its public key (SIGN_KEY.pub) into the loader,
# which refuses a kernel without a valid signature. By default a development key pair is
# made once in build/keys/ (outside the repository, never committed); a release build
# names its own key: make BOARD=pc SIGN_KEY=/path/to/release (the files must exist).
DEV_SIGN_KEY := build/keys/kernel-dev
SIGN_KEY     ?= $(DEV_SIGN_KEY)
KEY_SRC      := $(BUILD_DIR)/loader/kernel_key.c

# The loader shares the COM1 driver with the kernel, and the SLH-DSA verifier with the
# host signing tool; each is compiled for its own target.
LOADER_SRCS := $(sort $(wildcard boot/uefi/*.c)) drivers/uart16550/uart16550.c lib/slhdsa.c 	       lib/sha3.c lib/string.c
LOADER_OBJS := $(patsubst %,$(BUILD_DIR)/loader/%.o,$(LOADER_SRCS)) $(KEY_SRC:.c=.o)

KERNEL_SRCS := $(sort $(wildcard arch/x86_64/*.S arch/x86_64/*.c)) lib/kprintf.c lib/string.c lib/crc32.c lib/fdt.c lib/sha3.c lib/mlkem.c lib/mlkem1024.c lib/mldsa.c lib/mldsa87.c lib/chacha20poly1305.c lib/aml.c lib/hypervisor.c kernel/gpt.c \
	       $(sort $(wildcard board/pc/*.c)) drivers/uart16550/uart16550.c kernel/pmm.c \
	       kernel/selftest_pmm.c kernel/irq.c kernel/time.c kernel/thread.c kernel/heap.c \
	       kernel/console.c kernel/fb.c kernel/fbcon.c lib/font.c \
	       kernel/keyboard.c kernel/selftest_keyboard.c kernel/pointer.c kernel/selftest_pointer.c drivers/i8042/i8042.c drivers/pci/pci.c \
	       drivers/ahci/ahci.c drivers/nvme/nvme.c drivers/xhci/xhci.c drivers/virtio/virtio_blk.c drivers/virtio/virtio_input.c drivers/virtio_pci/virtio_pci.c drivers/usb/desc.c drivers/usb/hid.c drivers/usb/msc.c kernel/block.c fs/fat32.c kernel/exec.c kernel/shell.c \
	       kernel/user.c kernel/ipc.c kernel/perm.c kernel/selftest_user.c \
	       kernel/hardening.c kernel/selftest_hardening.c kernel/random.c kernel/random_seed.c kernel/keys.c
KERNEL_OBJS := $(patsubst %,$(BUILD_DIR)/kernel/%.o,$(KERNEL_SRCS))
DEPS	    := $(LOADER_OBJS:.o=.d) $(KERNEL_OBJS:.o=.d)

# -mno-red-zone and -mgeneral-regs-only: firmware interrupt handlers may run on our
# stack, and the loader must not depend on SSE state. -fshort-wchar: UEFI strings are
# 16-bit.
UEFI_CFLAGS := -target x86_64-unknown-windows -std=c17 -ffreestanding -fno-builtin \
	       -fno-stack-protector -fshort-wchar -mno-red-zone -mgeneral-regs-only \
	       -O2 -Wall -Wextra -Werror -ffile-prefix-map=$(CURDIR)=. \
	       -Iinclude -Iboot/uefi -MMD -MP $(CFLAGS_EXTRA)

# The kernel: an ELF executable linked at physical 2 MiB (arch/x86_64/kernel.ld), loaded
# there by the loader. No red zone and no SSE in the kernel (interrupts will use the
# stack; FPU state is not saved).
KERNEL_CFLAGS := -target x86_64-unknown-elf -std=c17 -ffreestanding -fno-builtin \
		 $(HARDEN_CFLAGS) -fno-pic -fno-pie -mno-red-zone -mgeneral-regs-only \
		 -mcmodel=small -O2 -g -Wall -Wextra -Werror -ffile-prefix-map=$(CURDIR)=. \
		 -Iinclude -MMD -MP $(TEST_CFLAGS) $(CFLAGS_EXTRA)
KERNEL_LDFLAGS := -nostdlib -static -z max-page-size=4096 --build-id=none \
		  -T arch/x86_64/kernel.ld

all: $(LOADER) $(KERNEL) $(KERNEL_SIG) $(DISK)

# Only the development key is ever made by the build; a missing release key stops it.
$(DEV_SIGN_KEY).pub: | $(SLHSIGN)
	$(call echo_cmd,KEYGEN,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(SLHSIGN) keygen $@ $(DEV_SIGN_KEY).key

$(KEY_SRC): $(SIGN_KEY).pub $(SLHSIGN)
	$(call echo_cmd,PUBKEY,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(SLHSIGN) pubkey-c $< $@

$(KEY_SRC:.c=.o): $(KEY_SRC)
	$(call echo_cmd,CC,$<)
	$(Q)$(CLANG) $(UEFI_CFLAGS) -c $< -o $@

$(KERNEL_SIG): $(KERNEL) $(SIGN_KEY).pub $(SLHSIGN)
	$(call echo_cmd,SIGN,$@)
	$(Q)$(SLHSIGN) sign $(SIGN_KEY).key $(KERNEL) $@
	$(Q)$(SLHSIGN) verify $(SIGN_KEY).pub $(KERNEL) $@

$(BUILD_DIR)/loader/%.c.o: %.c
	$(call echo_cmd,CC,$<)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CLANG) $(UEFI_CFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/%.c.o: %.c
	$(call echo_cmd,CC,$<)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/%.S.o: %.S
	$(call echo_cmd,AS,$<)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CLANG) $(KERNEL_CFLAGS) -D__ASSEMBLY__ -c $< -o $@

$(ELF): $(KERNEL_OBJS) arch/x86_64/kernel.ld
	$(call echo_cmd,LD,$@)
	$(Q)$(LD_LLD) $(KERNEL_LDFLAGS) -o $@ $(KERNEL_OBJS)

$(KERNEL): $(ELF)
	$(call echo_cmd,INSTALL,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)cp $< $@

$(LOADER): $(LOADER_OBJS)
	$(call echo_cmd,LD,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(LLD_LINK) -nologo -subsystem:efi_application -entry:efi_main -nodefaultlib \
		-out:$@ $(LOADER_OBJS)

# q35: a PCI Express PC. The ESP folder is served as a FAT disk (QEMU's vvfat); OVMF
# boots \EFI\BOOT\BOOTX64.EFI from it, the path for removable media; the loader then
# reads \OS001\KERNEL.ELF from the same disk. The test disk (FAT32, tests/disk/) is the
# second SATA disk, on the AHCI controller's port 1.
QEMU_ARGS := -M q35 -cpu max -m 1G -nic none \
	     -drive if=pflash,format=raw,readonly=on,file=$(OVMF) \
	     -drive format=raw,file=fat:rw:$(ESP) \
	     -drive if=none,format=raw,file=$(DISK),id=disk1 -device ide-hd,drive=disk1,bus=ide.1

run: all
	$(QEMU_X86) $(QEMU_ARGS) -serial stdio

debug: all
	@echo "Waiting for GDB: target remote :1234"
	$(QEMU_X86) $(QEMU_ARGS) -serial stdio -s -S

# User programs (user/x86_64/): assembled with the kernel's flags and linked by ld.lld
# straight into a flat binary that starts at its first byte (offset 0).
define user_rule
$(call user_bin,$(1)): $(1)
	$$(call echo_cmd,AS,$(1))
	$$(Q)mkdir -p $$(dir $$@)
	$$(Q)$$(CLANG) $$(KERNEL_CFLAGS) -D__ASSEMBLY__ -MT $$@ -c $(1) -o $$(@:.BIN=.S.o)
	$$(call echo_cmd,LD,$$@)
	$$(Q)$$(LD_LLD) -nostdlib -static --build-id=none --image-base=0 -Ttext=0 -e 0 --oformat=binary \
		-o $$@ $$(@:.BIN=.S.o)
endef
$(foreach s,$(USER_SRCS),$(eval $(call user_rule,$(s))))
-include $(USER_BINS:.BIN=.S.d)

$(DISK): $(MKFAT32) $(DISK_FILES)
	$(call echo_cmd,MKFAT32,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(MKFAT32) $@ $(DISK_SECTORS) $(DISK_TAIL) $(DISK_FILES)

# Bootable disk image (tools/mkdisk.c): a GPT disk whose EFI system partition holds the
# loader at the removable-media path and the kernel, as the ESP folder does, and the user
# programs in its root folder (the kernel starts HELLO.BIN from there). Written to
# a USB stick as it is; VMware uses it through os001-pc.vmdk, a "monolithicFlat"
# descriptor (VMware Virtual Disk Format 5.0) naming the image as its one flat extent.
# VirtualBox uses os001-pc.vhd, a fixed-size VHD: the image with a footer (tools/mkvhd.c).
IMAGE_MIB := 64
IMAGE	  := $(BUILD_DIR)/os001-pc.img
IMAGE_VMDK := $(BUILD_DIR)/os001-pc.vmdk
IMAGE_VHD := $(BUILD_DIR)/os001-pc.vhd
IMAGE_SECTORS := $(shell echo $$(( $(IMAGE_MIB) * 2048 )))

image: $(IMAGE) $(IMAGE_VMDK) $(IMAGE_VHD)

$(IMAGE_VHD): $(MKVHD) $(IMAGE)
	$(call echo_cmd,MKVHD,$@)
	$(Q)$(MKVHD) $(IMAGE) $@

$(IMAGE): $(MKDISK) $(LOADER) $(KERNEL) $(KERNEL_SIG) $(USER_BINS)
	$(call echo_cmd,MKDISK,$@)
	$(Q)$(MKDISK) $@ $(IMAGE_MIB) EFI/BOOT/BOOTX64.EFI=$(LOADER) OS001/KERNEL.ELF=$(KERNEL) \
		OS001/KERNEL.SIG=$(KERNEL_SIG) \
		$(foreach b,$(USER_BINS),$(notdir $(b))=$(b))

# Geometry as VMware gives IDE disks: 16 heads, 63 sectors per track.
$(IMAGE_VMDK): board/pc/pc.mk
	$(call echo_cmd,VMDK,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)printf '%s\n' '# Disk DescriptorFile' 'version=1' 'CID=fffffffe' \
		'parentCID=ffffffff' 'createType="monolithicFlat"' '' '# Extent description' \
		'RW $(IMAGE_SECTORS) FLAT "$(notdir $(IMAGE))" 0' '' '# The Disk Data Base' \
		'ddb.virtualHWVersion = "4"' 'ddb.adapterType = "ide"' \
		'ddb.geometry.cylinders = "$(shell echo $$(( $(IMAGE_SECTORS) / (16 * 63) )))"' \
		'ddb.geometry.heads = "16"' 'ddb.geometry.sectors = "63"' > $@
