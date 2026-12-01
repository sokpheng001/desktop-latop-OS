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
QEMU_X86 ?= qemu-system-x86_64

# UEFI firmware for QEMU (OVMF, from EDK II): Homebrew's QEMU ships it; on Debian it is
# in the qemu-system-data or ovmf package.
OVMF ?= $(firstword $(wildcard /opt/homebrew/share/qemu/edk2-x86_64-code.fd \
	/usr/local/share/qemu/edk2-x86_64-code.fd /usr/share/qemu/edk2-x86_64-code.fd \
	/usr/share/ovmf/OVMF.fd /usr/share/OVMF/OVMF.fd))

ifneq ($(KERNEL_TEST),)
$(error KERNEL_TEST is not supported on BOARD=pc yet)
endif

BUILD_DIR := build/pc
ESP	  := $(BUILD_DIR)/esp
LOADER	  := $(ESP)/EFI/BOOT/BOOTX64.EFI

LOADER_SRCS := $(sort $(wildcard boot/uefi/*.c))
LOADER_OBJS := $(patsubst %,$(BUILD_DIR)/%.o,$(LOADER_SRCS))
DEPS	    := $(LOADER_OBJS:.o=.d)

# -mno-red-zone and -mgeneral-regs-only: firmware interrupt handlers may run on our
# stack, and the loader must not depend on SSE state. -fshort-wchar: UEFI strings are
# 16-bit.
UEFI_CFLAGS := -target x86_64-unknown-windows -std=c17 -ffreestanding -fno-builtin \
	       -fno-stack-protector -fshort-wchar -mno-red-zone -mgeneral-regs-only \
	       -O2 -Wall -Wextra -Werror -ffile-prefix-map=$(CURDIR)=. \
	       -Iinclude -Iboot/uefi -MMD -MP $(CFLAGS_EXTRA)

all: $(LOADER)

$(BUILD_DIR)/boot/uefi/%.c.o: boot/uefi/%.c
	$(call echo_cmd,CC,$<)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(CLANG) $(UEFI_CFLAGS) -c $< -o $@

$(LOADER): $(LOADER_OBJS)
	$(call echo_cmd,LD,$@)
	$(Q)mkdir -p $(dir $@)
	$(Q)$(LLD_LINK) -nologo -subsystem:efi_application -entry:efi_main -nodefaultlib \
		-out:$@ $(LOADER_OBJS)

# q35: a PCI Express PC. The ESP folder is served as a FAT disk (QEMU's vvfat); OVMF
# boots \EFI\BOOT\BOOTX64.EFI from it, the path for removable media.
QEMU_ARGS := -M q35 -m 1G -nic none \
	     -drive if=pflash,format=raw,readonly=on,file=$(OVMF) \
	     -drive format=raw,file=fat:rw:$(ESP)

run: all
	$(QEMU_X86) $(QEMU_ARGS) -serial stdio

debug: all
	@echo "Waiting for GDB: target remote :1234"
	$(QEMU_X86) $(QEMU_ARGS) -serial stdio -s -S
