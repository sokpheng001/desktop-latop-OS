# Project: Wyrm OS
# Date: 2026-11-25
# Authors: kwan, oda, sokpheng001
#
# Top-level build. Out-of-tree: everything is written to build/<board>/.
# Run `make help` for targets and variables.

# ---------------------------------------------------------------------------
# User-overridable variables
# ---------------------------------------------------------------------------
BOARD         ?= virt
CROSS_COMPILE ?= aarch64-elf-
V             ?= 0
CFLAGS_EXTRA  ?=
KERNEL_TEST   ?=
QEMU          ?= qemu-system-aarch64
CLANG_FORMAT  ?= clang-format

BOARDS := virt rpi4 pc
ifeq ($(filter $(BOARD),$(BOARDS)),)
$(error Unknown BOARD '$(BOARD)'. Supported: $(BOARDS))
endif

# pc: x86_64 PCs with UEFI (board/pc/pc.mk); the others are AArch64.
ifeq ($(BOARD),pc)
ARCH := x86_64
else
ARCH := aarch64
endif

# ---------------------------------------------------------------------------
# Quiet / verbose output
# ---------------------------------------------------------------------------
ifeq ($(V),1)
Q    :=
echo_cmd =
else
Q    := @
echo_cmd = @printf '  %-7s %s\n' $(1) $(2);
endif

# Files checked by format / check-format (every board).
FMT_FILES := $(shell find arch board boot kernel drivers fs lib include tests tools \
		-type f \( -name '*.c' -o -name '*.h' \) 2>/dev/null | sort)

# Compiler hardening for the kernels of every board (docs/SECURITY.md):
# -fstack-protector-strong: a canary (kernel/hardening.c) guards every function with a
#   local array or a local whose address is taken; -mstack-protector-guard=global: the
#   canary is one global variable, as there is no thread-local storage in the kernel.
# -ftrivial-auto-var-init=zero: local variables start at zero, so a missed
#   initialisation cannot leak old stack contents or act on leftover values.
# -fno-strict-overflow, -fno-delete-null-pointer-checks: the compiler must not remove
#   overflow or NULL checks on the grounds that the C standard calls the case undefined.
# -Wformat=2 -Wvla: format strings must be literals; no variable-length arrays, whose
#   size an attacker could drive past the end of the stack.
HARDEN_CFLAGS := -fstack-protector-strong -mstack-protector-guard=global \
		 -ftrivial-auto-var-init=zero -fno-strict-overflow \
		 -fno-delete-null-pointer-checks -Wformat=2 -Wvla

# Every board boots with a test disk (a virtio block device on virt, an SD card on
# rpi4, a second SATA disk on pc): 131072 sectors of 512 bytes (64 MiB, a power of
# two as QEMU's SD card needs), holding a FAT32 file system with the files in tests/disk/, made by our own host tool
# tests/mkfat32.c. The last DISK_TAIL sectors stay outside the file system for the
# disk self-test to write.
HOSTCC       ?= cc
MKFAT32      := build/host/mkfat32
DISK          = $(BUILD_DIR)/disk.img
DISK_SECTORS := 131072
DISK_TAIL    := 3
# User programs stored on the disk (user/README.md): user/<arch>/<name>.S is assembled
# and turned into the flat binary $(BUILD_DIR)/user/<NAME>.BIN, an upper-case 8.3 name.
# Recursive (=): BUILD_DIR is only set once the board's rules are read.
USER_SRCS  := $(sort $(wildcard user/$(ARCH)/*.S))
user_bin    = $(BUILD_DIR)/user/$(shell echo '$(basename $(notdir $(1)))' | tr 'a-z' 'A-Z').BIN
USER_BINS   = $(foreach s,$(USER_SRCS),$(call user_bin,$(s)))
DISK_FILES  = $(sort $(wildcard tests/disk/*.TXT)) $(USER_BINS)

$(MKFAT32): tests/mkfat32.c
	$(call echo_cmd,HOSTCC,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(HOSTCC) -std=c17 -O2 -Wall -Wextra -Werror $< -o $@

# Bootable PC disk images (make BOARD=pc image): a GPT disk with an EFI system partition.
MKDISK := build/host/mkdisk

$(MKDISK): tools/mkdisk.c
	$(call echo_cmd,HOSTCC,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(HOSTCC) -std=c17 -O2 -Wall -Wextra -Werror $< -o $@

# SLH-DSA keys and signatures for the boot chain (tools/slhsign.c, lib/slhdsa.c).
SLHSIGN := build/host/slhsign

$(SLHSIGN): tools/slhsign.c lib/slhdsa.c lib/sha3.c include/lib/slhdsa.h include/kernel_sig.h
	$(call echo_cmd,HOSTCC,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(HOSTCC) -std=c17 -O2 -Wall -Wextra -Werror -Iinclude tools/slhsign.c lib/slhdsa.c \
		lib/sha3.c -o $@

# Kernel signatures (include/kernel_sig.h): the build signs KERNEL.ELF with SIGN_KEY's
# secret key (SIGN_KEY.key) and builds its public key (SIGN_KEY.pub) into the UEFI
# loaders, which refuse a kernel without a valid signature. By default a development key
# pair is made once in build/keys/ (outside the repository, never committed) and used by
# every board; a release build names its own key: make SIGN_KEY=/path/to/release (the
# files must exist).
DEV_SIGN_KEY := build/keys/kernel-dev
SIGN_KEY     ?= $(DEV_SIGN_KEY)

# Only the development key is ever made by the build; a missing release key stops it.
$(DEV_SIGN_KEY).pub: | $(SLHSIGN)
	$(call echo_cmd,KEYGEN,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(SLHSIGN) keygen $@ $(DEV_SIGN_KEY).key

# Fixed-size VHD copy of the image for VirtualBox (tools/mkvhd.c).
MKVHD := build/host/mkvhd

$(MKVHD): tools/mkvhd.c
	$(call echo_cmd,HOSTCC,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(HOSTCC) -std=c17 -O2 -Wall -Wextra -Werror $< -o $@

.PHONY: all run debug image uefi uefi-run test format check-format clean distclean help
.DEFAULT_GOAL := all

ifeq ($(ARCH),x86_64)
include board/pc/pc.mk
else

# ---------------------------------------------------------------------------
# Toolchain
# ---------------------------------------------------------------------------
CC      := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy

# -mgeneral-regs-only: FP/SIMD is not enabled at boot, so the compiler must not use it.
# -mstrict-align: with the MMU off all memory is Device type, where unaligned access faults.
# -fno-tree-loop-distribute-patterns: stop GCC turning the loop inside memset into a call
# to memset (infinite recursion).
# -ffile-prefix-map: keep absolute build paths out of debug info (reproducible builds).
CPUFLAGS := -mcpu=cortex-a72 -mgeneral-regs-only -mstrict-align
CFLAGS   := -std=c17 -ffreestanding -fno-builtin $(HARDEN_CFLAGS) -fno-pie \
	    -fno-tree-loop-distribute-patterns \
	    -O2 -g -Wall -Wextra -Werror $(CPUFLAGS) \
	    -ffile-prefix-map=$(CURDIR)=. \
	    -Iinclude -Iboard/$(BOARD) \
	    -MMD -MP $(CFLAGS_EXTRA)
# Recursive (=) so assembly also sees flags added below, such as -DKERNEL_TEST_<name>.
ASFLAGS   = $(CFLAGS) -D__ASSEMBLY__
LDFLAGS  := -Wl,-L,arch/$(ARCH) -nostdlib -static -no-pie -Wl,--build-id=none -Wl,--fatal-warnings -Wl,-z,noexecstack
LDLIBS   := -lgcc

# ---------------------------------------------------------------------------
# Sources and outputs
# ---------------------------------------------------------------------------
BUILD_DIR := build/$(BOARD)

# Self-test kernels (kernel/selftest.c) build into their own directory.
ifneq ($(KERNEL_TEST),)
BUILD_DIR := build/$(BOARD)-test-$(KERNEL_TEST)
CFLAGS    += -DKERNEL_SELFTEST -DKERNEL_TEST_$(shell echo '$(KERNEL_TEST)' | tr 'a-z-' 'A-Z_')
endif
LDSCRIPT  := board/$(BOARD)/linker.ld
LDSCRIPTS := $(LDSCRIPT) arch/$(ARCH)/kernel.ld

SRC_DIRS  := arch/$(ARCH) board/$(BOARD) kernel lib fs
# Each board lists the drivers it needs in board/<board>/board.mk (DRIVERS := pl011 ...).
DRIVERS   :=
-include board/$(BOARD)/board.mk
SRC_DIRS  += $(addprefix drivers/,$(DRIVERS))

SRCS := $(sort $(foreach d,$(SRC_DIRS),$(wildcard $(d)/*.c $(d)/*.S)))
OBJS := $(patsubst %,$(BUILD_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

ELF  := $(BUILD_DIR)/wyrm.elf
IMG  := $(BUILD_DIR)/kernel8.img

# Boards QEMU cannot describe on its own ship a Device Tree source for QEMU runs.
DTC       ?= dtc
QEMU_DTS  := $(wildcard board/$(BOARD)/qemu.dts)


QEMU_DTB  := $(if $(QEMU_DTS),$(BUILD_DIR)/qemu.dtb)

# ---------------------------------------------------------------------------
# QEMU
# ---------------------------------------------------------------------------
# The raw image carries the arm64 image header, so QEMU passes the Device Tree in x0.
ifeq ($(BOARD),virt)
# force-legacy=false: QEMU's virtio-mmio devices use the modern (version 2) interface.
QEMU_ARGS := -M virt -cpu cortex-a72 -m 1G -nic none -nographic -kernel $(IMG) \
	     -global virtio-mmio.force-legacy=false \
	     -drive if=none,format=raw,file=$(DISK),id=disk0 -device virtio-blk-device,drive=disk0 \
	     -device ramfb -device virtio-keyboard-device
else
QEMU_ARGS := -M raspi4b -serial stdio -display none -kernel $(IMG) -dtb $(QEMU_DTB) \
	     -drive if=sd,format=raw,file=$(DISK)
endif

# ---------------------------------------------------------------------------
# Targets
# ---------------------------------------------------------------------------

ifeq ($(strip $(SRCS)),)
all:
	@echo "No sources for BOARD=$(BOARD) yet; nothing to build."
else
all: $(IMG) $(QEMU_DTB) $(DISK)
endif

$(BUILD_DIR)/disk.img: $(MKFAT32) $(DISK_FILES)
	$(call echo_cmd,MKFAT32,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(MKFAT32) $@ $(DISK_SECTORS) $(DISK_TAIL) $(DISK_FILES)

# Assembled with the kernel's flags; only .text goes into the flat binary.
define user_rule
$(call user_bin,$(1)): $(1)
	$$(call echo_cmd,AS,$(1))
	$$(Q)mkdir -p $$(dir $$@)
	$$(Q)$$(CC) $$(ASFLAGS) -MT $$@ -c $(1) -o $$(@:.BIN=.S.o)
	$$(call echo_cmd,OBJCOPY,$$@)
	$$(Q)$$(OBJCOPY) -O binary -j .text $$(@:.BIN=.S.o) $$@
endef
$(foreach s,$(USER_SRCS),$(eval $(call user_rule,$(s))))
-include $(USER_BINS:.BIN=.S.d)

$(BUILD_DIR)/qemu.dtb: $(QEMU_DTS)
	$(call echo_cmd,DTC,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(DTC) -I dts -O dtb -o $@ $<

$(ELF): $(OBJS) $(LDSCRIPTS)
	$(call echo_cmd,LD,$@)
	$(Q)$(CC) $(CFLAGS) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $(OBJS) $(LDLIBS)

$(IMG): $(ELF)
	$(call echo_cmd,OBJCOPY,$@)
	$(Q)$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/%.c.o: %.c
	$(call echo_cmd,CC,$<)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.S.o: %.S
	$(call echo_cmd,AS,$<)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CC) $(ASFLAGS) -c $< -o $@

run: all
	$(QEMU) $(QEMU_ARGS)

# Waits for GDB on tcp::1234 before the first instruction.
debug: all
	@echo "Waiting for GDB: target remote :1234  (symbols: $(ELF))"
	$(QEMU) $(QEMU_ARGS) -s -S

# ---------------------------------------------------------------------------
# AArch64 UEFI loader (Phase 9, boot/uefi-aarch64/): make BOARD=virt uefi builds
# \EFI\BOOT\BOOTAA64.EFI in an EFI system partition folder, a PE32+ application built
# with clang (aarch64 Windows/COFF target) and lld-link, as the PC's loader is.
# make BOARD=virt uefi-run boots it in QEMU virt with UEFI firmware (edk2).
# ---------------------------------------------------------------------------
CLANG	  ?= clang
LLD_LINK  ?= lld-link
UEFI_ESP  := $(BUILD_DIR)/uefi/esp
UEFI_AA64 := $(UEFI_ESP)/EFI/BOOT/BOOTAA64.EFI
# The loader shares kload.c and devpath.c with the PC's loader, and the SLH-DSA verifier
# with the host signing tool; the kernel it loads is this board's, signed (KERNEL.SIG).
UEFI_AA64_SRCS := $(sort $(wildcard boot/uefi-aarch64/*.c)) boot/uefi/kload.c \
		  boot/uefi/devpath.c boot/uefi/screenmode.c lib/slhdsa.c \
		  lib/sha3.c lib/string.c
UEFI_KEY_SRC   := $(BUILD_DIR)/uefi/kernel_key.c
UEFI_AA64_OBJS := $(patsubst %,$(BUILD_DIR)/uefi/%.o,$(UEFI_AA64_SRCS)) $(UEFI_KEY_SRC:.c=.o)
UEFI_KERNEL    := $(UEFI_ESP)/WYRM/KERNEL.ELF
UEFI_KERNEL_SIG := $(UEFI_ESP)/WYRM/KERNEL.SIG
# -mgeneral-regs-only: the loader must not depend on FP/SIMD state; -fshort-wchar: UEFI
# strings are 16-bit.
UEFI_AA64_CFLAGS := -target aarch64-unknown-windows -std=c17 -ffreestanding -fno-builtin \
		    -fno-stack-protector -fshort-wchar -mgeneral-regs-only -O2 -Wall -Wextra \
		    -Werror -ffile-prefix-map=$(CURDIR)=. -Iinclude -Iboot/uefi -MMD -MP \
		    $(CFLAGS_EXTRA)
# UEFI firmware for 64-bit ARM QEMU machines (edk2): Homebrew's QEMU ships it; on Debian
# it is in the qemu-efi-aarch64 package.
UEFI_FW_AA64 ?= $(firstword $(wildcard /opt/homebrew/share/qemu/edk2-aarch64-code.fd \
	/usr/local/share/qemu/edk2-aarch64-code.fd /usr/share/qemu/edk2-aarch64-code.fd \
	/usr/share/AAVMF/AAVMF_CODE.fd))

# The test disk too: the kernel the loader starts mounts it, as in the plain virt run.
uefi: $(UEFI_AA64) $(UEFI_KERNEL) $(UEFI_KERNEL_SIG) $(DISK)

$(UEFI_KEY_SRC): $(SIGN_KEY).pub $(SLHSIGN)
	$(call echo_cmd,PUBKEY,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(SLHSIGN) pubkey-c $< $@

$(UEFI_KEY_SRC:.c=.o): $(UEFI_KEY_SRC)
	$(call echo_cmd,CC,$<)
	$(Q)$(CLANG) $(UEFI_AA64_CFLAGS) -c $< -o $@

$(UEFI_KERNEL): $(ELF)
	$(call echo_cmd,INSTALL,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)cp $< $@

$(UEFI_KERNEL_SIG): $(UEFI_KERNEL) $(SIGN_KEY).pub $(SLHSIGN)
	$(call echo_cmd,SIGN,$@)
	$(Q)$(SLHSIGN) sign $(SIGN_KEY).key $(UEFI_KERNEL) $@
	$(Q)$(SLHSIGN) verify $(SIGN_KEY).pub $(UEFI_KERNEL) $@

$(BUILD_DIR)/uefi/%.c.o: %.c
	$(call echo_cmd,CC,$<)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CLANG) $(UEFI_AA64_CFLAGS) -c $< -o $@

$(UEFI_AA64): $(UEFI_AA64_OBJS)
	$(call echo_cmd,LD,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(LLD_LINK) -nologo -machine:arm64 -subsystem:efi_application -entry:efi_main \
		-nodefaultlib -out:$@ $(UEFI_AA64_OBJS)

# ACPI off: the firmware then hands over QEMU's device tree, which the kernel needs
# (with ACPI only, the loader stops; docs/ROADMAP.md, Phase 9).
uefi-run: uefi
	$(QEMU) -M virt,acpi=off -cpu cortex-a72 -m 1G -nic none \
		-drive if=pflash,format=raw,readonly=on,file=$(UEFI_FW_AA64) \
		-drive format=raw,file=fat:rw:$(UEFI_ESP) \
		-global virtio-mmio.force-legacy=false \
		-drive if=none,format=raw,file=$(DISK),id=disk0 \
		-device virtio-blk-device,drive=disk0 -device ramfb \
		-device virtio-keyboard-device -nographic

# Bootable AArch64 disk image (make BOARD=virt image): the PC image's layout
# (tools/mkdisk.c), a GPT disk whose EFI system partition holds the loader at the
# removable-media path for 64-bit ARM (\EFI\BOOT\BOOTAA64.EFI, UEFI 2.10, 3.5.1.1), the
# signed kernel and the user programs. UEFI firmware boots it from a plain disk, with no
# boot entry set up first, as a virtual machine or an ARM PC does. Rebuilt when this
# Makefile changes, as the file list lives here.
ifeq ($(BOARD),virt)
IMAGE_MIB := 64
IMAGE	  := $(BUILD_DIR)/wyrm-arm64.img

image: $(IMAGE)

$(IMAGE): $(MKDISK) $(UEFI_AA64) $(UEFI_KERNEL) $(UEFI_KERNEL_SIG) $(USER_BINS) Makefile
	$(call echo_cmd,MKDISK,$@)
	$(Q)$(MKDISK) $@ $(IMAGE_MIB) EFI/BOOT/BOOTAA64.EFI=$(UEFI_AA64) \
		WYRM/KERNEL.ELF=$(UEFI_KERNEL) WYRM/KERNEL.SIG=$(UEFI_KERNEL_SIG) \
		$(foreach b,$(USER_BINS),$(notdir $(b))=$(b))
else
image:
	@echo "image: only for BOARD=virt or BOARD=pc" >&2; exit 1
endif

-include $(UEFI_AA64_OBJS:.o=.d)

endif # ARCH

test:
	@tests=$$(find tests -maxdepth 1 -name '*.sh' 2>/dev/null | sort); \
	if [ -z "$$tests" ]; then echo "No tests yet."; exit 0; fi; \
	for t in $$tests; do \
		echo "  TEST    $$t"; \
		sh $$t || exit 1; \
	done

format:
ifneq ($(strip $(FMT_FILES)),)
	$(Q)$(CLANG_FORMAT) -i $(FMT_FILES)
endif

check-format:
ifneq ($(strip $(FMT_FILES)),)
	$(Q)$(CLANG_FORMAT) --dry-run --Werror $(FMT_FILES)
endif
	@echo "Format OK."

clean:
	$(Q)rm -rf $(BUILD_DIR)

distclean:
	$(Q)rm -rf build

help:
	@echo "Wyrm OS build"
	@echo ""
	@echo "Targets:"
	@echo "  all           Build build/<board>/wyrm.elf, kernel8.img (and qemu.dtb if the board has one)"
	@echo "  run           Build and boot in QEMU"
	@echo "  uefi          BOARD=virt: the AArch64 UEFI loader (BOOTAA64.EFI); uefi-run boots it"
	@echo "  debug         Boot in QEMU halted, waiting for GDB on :1234"
	@echo "  image         BOARD=pc: bootable disk image build/pc/wyrm-pc.img (USB stick) and"
	@echo "                wyrm-pc.vmdk (VMware); see board/pc/README.md"
	@echo "                BOARD=virt: build/virt/wyrm-arm64.img, booted by AArch64 UEFI"
	@echo "  test          Run every tests/*.sh"
	@echo "  format        Format C sources and headers with clang-format"
	@echo "  check-format  Fail if any C source or header is not formatted"
	@echo "  clean         Remove build/<board>/"
	@echo "  distclean     Remove build/"
	@echo "  help          Show this help"
	@echo ""
	@echo "Variables:"
	@echo "  BOARD=virt|rpi4|pc       Target board (default: virt; pc: x86_64 UEFI, built with clang)"
	@echo "  CROSS_COMPILE=<prefix>   Toolchain prefix (default: aarch64-elf-)"
	@echo "  V=1                      Show full commands"
	@echo "  CFLAGS_EXTRA=<flags>     Extra compiler flags"
	@echo "  KERNEL_TEST=<name>       Build a self-test kernel (e.g. fault) into build/<board>-test-<name>/"

-include $(DEPS)
