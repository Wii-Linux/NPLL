#
# NPLL - Makefile
#
# Copyright (C) 2025-2026 Techflash
#

ifeq ($(HOSTCC),)
HOSTCC := $(CC)
endif

ifeq ($(HOSTLDFLAGS),)
HOSTLDFLAGS := $(LDFLAGS)
endif

ifneq ($(LLVM),1)
ifneq ($(uname -m),ppc)
CROSS_PREFIX ?= $(word 1, \
	$(if $(shell command -v powerpc-unknown-linux-gnu-gcc),powerpc-unknown-linux-gnu-) \
	$(if $(shell command -v powerpc-linux-gnu-gcc),powerpc-linux-gnu-) \
	)
ifeq ($(CROSS_PREFIX),)
$(warning WARNING: Unable to autodetect PowerPC cross-toolchain, Using host CC=$(CC) AR=$(AR), you can set the PowerPC cross-toolchain prefix with CROSS_PREFIX)
else
CC := $(CROSS_PREFIX)gcc
LD := $(CROSS_PREFIX)ld
AR := $(CROSS_PREFIX)ar
OBJCOPY := $(CROSS_PREFIX)objcopy
NM := $(CROSS_PREFIX)nm
READELF := $(CROSS_PREFIX)readelf
LIBS := -lgcc
endif
endif
else
ifeq ($(LLVM_PREFIX),)
LLVM_PREFIX := llvm-
endif
ifeq ($(CLANG),)
CLANG := clang
endif
ifeq ($(LLD),)
LLD := $(shell command -v ld.lld)
ifeq ($(LLD),)
$(warning WARNING: No system LLD detected while trying to do LLVM build, will attempt to use system LD, which whill probably fail)
endif
endif

CC := $(CLANG) -target powerpc-none-eabi
LD := $(CC)
AR := $(LLVM_PREFIX)ar
OBJCOPY := $(LLVM_PREFIX)objcopy
NM := $(LLVM_PREFIX)nm
READELF := $(LLVM_PREFIX)readelf
LIBS :=
endif

ifeq ($(LLVM),1)
OBJCOPY_IS_LLVM := $(shell $(OBJCOPY) --version 2>/dev/null | grep -qi '^llvm-objcopy' && echo 1)
endif

VERSION := $(word 1, \
	$(if $(shell command -v git && [ -d .git ]),$(shell git describe --tags --always --dirty)) \
	)
ifeq ($(VERSION),)
VERSION := "unknown"
endif

# for building MINI
# the basename dance is a hack, since MINI needs a very specific value of WIIDEV.
# If the path to your cross compiler looks like:
# /path/to/whatever/armeb-eabi-gcc/bin/armeb-eabi-gcc
# Then MINI needs WIIDEV=/path/to/whatever/armeb-eabi-gcc
# List of toolchain prefixes to try (in order of preference)
ARM_TOOLCHAIN_PREFIXES := armeb-eabi- armeb-none-eabi- armeb-unknown-eabi-

define find_arm_toolchain
$(foreach prefix,$(ARM_TOOLCHAIN_PREFIXES), \
	$(if $(shell command -v $(prefix)gcc), \
		$(prefix)))
endef

ARM_TOOLCHAIN_PREFIX ?= $(word 1,$(strip $(find_arm_toolchain)))

ifeq ($(ARM_TOOLCHAIN_PREFIX),)
ifneq ($(DEVKITARM),)
# use devkitPro devkitarm-gcc
ARM_TOOLCHAIN_PREFIX := arm-none-eabi-
WIIDEV := $(DEVKITARM)
else
$(error FATAL: Unable to autodetect ARM Big-Endian EABI cross-toolchain for building MINI.  Please set the ARM_TOOLCHAIN_PREFIX environment variable or provide one of the following in your PATH: $(foreach prefix,$(ARM_TOOLCHAIN_PREFIXES),$(prefix)gcc ))
endif
endif

WIIDEV ?= $(shell dirname "$$(dirname "$$(command -v $(ARM_TOOLCHAIN_PREFIX)gcc)")")
ifeq ($(WIIDEV),)
$(error FATAL: Unable to determine WIIDEV path from $(ARM_TOOLCHAIN_PREFIX)gcc)
endif

export WIIDEV
export ARM_TOOLCHAIN_PREFIX

LD ?= ld
OBJCOPY ?= objcopy
NM ?= nm
READELF ?= readelf
ELF2DOL ?= elf2dol
ifeq ($(shell command -v $(ELF2DOL)),)
$(warning WARNING $(ELF2DOL) not found, you can get elf2dol from devkitPro gamecube-tools, will skip building DOL)
BUILD_DOL := 0
endif

ifeq ($(VERBOSE),1)
HIDE :=
# for libfdt
VECHO := echo
else
HIDE := @
VECHO := @echo
endif

HOSTCFLAGS := -O3 -Wall -Wextra -Wformat=2

ASFLAGS :=
ifeq ($(LLVM),1)
# Clang has no -mrelocatable, but its -fPIC code goes through .got2 just the same;
# the pointers in data are covered by the list imgpack --corefix builds.
# (and no merging of globals, which would tie resident ones to the image's)
COMPILER_SPECIFIC_CFLAGS := -Wshift-overflow -fPIC -mllvm -enable-global-merge=false
# what code built for an image needs, on top of being relocatable
IMG_RELOC_CFLAGS :=
# lld generates the code for LTO as non-PIC for a static link, whatever -fPIC says
LTO_CFLAGS :=
ifneq ($(LLD),)
COMPILER_SPECIFIC_LDFLAGS := --ld-path=$(LLD)
else
COMPILER_SPECIFIC_LDFLAGS :=
endif
else
# -mbss-plt since secure-PLT (the default on e.g. Debian) gets its GOT pointer through
# 16-bit relocations in the code, which images can't have
COMPILER_SPECIFIC_CFLAGS := -meabi -Wshift-overflow=2 -msdata=none -mrelocatable -mbss-plt
# (relocatable, without a .fixup of their own)
IMG_RELOC_CFLAGS := -mrelocatable-lib
LTO_CFLAGS := -flto=auto
COMPILER_SPECIFIC_LDFLAGS :=
endif
# NPLL doesn't save FP state yet, even though Gekko/Broadway/Espresso all have hardware FPUs
CFLAGS  := -mregnames -msoft-float -mcpu=750 -Iinclude -Ibuild/gen -isystem external/dtc/libfdt -isystem external/lwext4/include -ggdb3 -nostdinc -ffreestanding -fno-omit-frame-pointer '-DVERSION="$(VERSION)"' -D__BSD_VISIBLE=1
ifeq ($(TRACE),1)
CFLAGS  += -DDO_TRACE
endif
# no UI, only logs
ifeq ($(LOGS_ONLY),1)
CFLAGS  += -DDEBUG_ONLY_LOGS
endif
# EMBEDDED={/path/to/npll.cfg, or "exit"}: no menu, input drivers, or MEM1 training.  Once init
# is done, boot the default entry of the built-in config, or exit to the loader.
ifneq ($(EMBEDDED),)
CFLAGS  += -DEMBEDDED
ifeq ($(EMBEDDED),exit)
CFLAGS  += -DEMBEDDED_EXIT
else
CFLAGS  += -DEMBEDDED_CONFIG
ifneq ($(shell test -f "$(EMBEDDED)" && grep -q '^default=' "$(EMBEDDED)" && echo ok),ok)
$(error FATAL: EMBEDDED=$(EMBEDDED) is neither "exit" nor a config file with a default entry)
endif
endif
endif
CFLAGS  += -Os $(LTO_CFLAGS) -ffunction-sections -fdata-sections -fno-stack-protector -Wall -Wextra -Wformat=2 -Wconversion -Wsign-conversion -Wshadow -Wundef -Wstrict-overflow=5 -Wtype-limits $(COMPILER_SPECIFIC_CFLAGS)
LDFLAGS := $(COMPILER_SPECIFIC_LDFLAGS) -nostdlib -nostartfiles -Wl,-no-pie,--no-warn-mismatch -ffreestanding
# .resident is code and data both, and images are a single blob, newer GNU ld complains about that
RWX_LDFLAGS :=
ifneq ($(LLVM),1)
ifneq ($(shell $(LD) --help 2>/dev/null | grep -e --no-warn-rwx-segments),)
RWX_LDFLAGS := -Wl,--no-warn-rwx-segments
endif
endif
# for the images' own links, which have no use for a build ID or an executable stack
IMG_LDFLAGS := $(COMPILER_SPECIFIC_LDFLAGS) $(RWX_LDFLAGS) -Wl,--build-id=none,-z,noexecstack
# -mllvm is only for code generation, Clang warns about it when there's none to do
LDFLAGS_FINAL := $(filter-out -mllvm -enable-global-merge=false,$(CFLAGS)) -g0 $(LDFLAGS) $(RWX_LDFLAGS) -Wl,--gc-sections
ifeq ($(LLVM),1)
# the stand-ins for the images' half of split objects overlap each other, on purpose
LDFLAGS_FINAL += -Wl,--no-check-sections
endif

# The fixed-address bootstrap deliberately uses absolute linker symbols while
# it copies and fixes the relocatable runtime image.
build/bs1.o build/entry.o: CFLAGS := $(filter-out -mrelocatable,$(CFLAGS))

# Bootstrap
SOURCE  := bs1.S entry.S init.c tiny_usbgecko.c platOps_debug.c
# CPU plumbing
SOURCE  += cpu_asm.S exception_entry.S irq_asm.S thread_asm.S cpu.c exception.c irq.c
# Core subsystems
SOURCE  += allocator.c timer.c panic.c drivers.c i2c.c usb_hooks.c output.c main.c sysinfo.c video.c elf.c elf_asm.S dol.c log.c cleanup.c wiimote_pairing.c wii_configs.c
SOURCE  += block.c partition.c fs.c iostats.c lowimage.c lz4.c image.c hollywood_crypto.c vi_hooks.c wii_hooks.c
# libc, compiler support, etc
SOURCE  += libc/printf.c libc/output.c libc/string.c libc/ctype.c libc/stdlib.c libc/string_asm.S libc/cc-runtime.c stack_protector.c font.c
# Bus drivers
SOURCE  += drivers/exi.c drivers/rtc.c
SOURCE  += drivers/sdmmc/mmc.c
ifeq ($(EMBEDDED),)
# UI
SOURCE  += menu.c tools.c input.c
# Input Drivers
SOURCE  += drivers/si.c
endif
ifneq ($(EMBEDDED),exit)
SOURCE  += config.c
endif

# Loadable images, compressed into the image store in low MEM1, loaded on demand.
# Order matters, it's the enum imageId order.  It's also the order drivers init
# in within a type (link order): NAND must init before SDMMC, as on Wii U the eMMC
# (MLC) WFS reads through the SCFM overlay, which nandInit() loads from the SLC.
# Both are DRIVER_TYPE_BLOCK and BLOCK is the last init pass, so a NEED_DEP gate
# could never retry.
IMAGES  := wii gcn wiiu rsw otp eep i2ceng gpioi2c fb usbgecko ahb sffs scfm usb usbhcd nand sdmmc sdgecko memcard di usbmsc usbhub usbhid usbbt aes sha1 gpio smc vi iso9660 ext4 fat wfs fdt
ifneq ($(EMBEDDED),)
IMAGES  := $(filter-out rsw usbhid usbbt,$(IMAGES))
endif
# images whose symbols later images may use (they have to come later in the list, and wait for it in their init)
IMG_EXPORTS := ahb sffs scfm usb
# referred to by code which no link ends up with, and never defined
IMG_UNUSED_SYMS := ext4_extract_xattr_name ext4_get_xattr_name_prefix ext4_xattr_get ext4_xattr_list
# only the one for the console we are on is kept
IMG_wii_SRC := wii/init.c wii/ios_ipc.c wii/ios_es.c wii/ios_fs.c wii/ioshax.c wii/mini_ipc.c wii/memtrain.c $(foreach v,boot self linux,armboot_$(v)_bin.c)
ifeq ($(EMBEDDED),)
IMG_wii_SRC += memtrain_blob.S
endif
IMG_gcn_SRC := gamecube/init.c
IMG_wiiu_SRC := wiiu/init.c
IMG_rsw_SRC := drivers/reset_switch.c
IMG_otp_SRC := drivers/hollywood_otp.c
IMG_eep_SRC := drivers/seeprom.c
IMG_i2ceng_SRC := drivers/bollywood_i2c.c
IMG_gpioi2c_SRC := drivers/hollywood_gpio_i2c.c
IMG_fb_SRC := drivers/latte_framebuffer.c
IMG_usbgecko_SRC := drivers/usbgecko.c
IMG_nand_SRC := drivers/hollywood_nand.c
IMG_sdmmc_SRC := drivers/hollywood_sdmmc.c drivers/sdmmc/sdhc.c
IMG_sdgecko_SRC := drivers/sdgecko.c drivers/sdmmc/sdspi.c
IMG_memcard_SRC := drivers/memcard.c
IMG_di_SRC := drivers/di.c
IMG_aes_SRC := drivers/hollywood_aes.c
IMG_sha1_SRC := drivers/hollywood_sha1.c
IMG_gpio_SRC := drivers/hollywood_gpio.c
IMG_smc_SRC := drivers/wiiu_smc.c
IMG_vi_SRC := drivers/vi.c
IMG_iso9660_SRC := fs/iso9660.c
include external/lwext4/Makefile.npll
LWEXT4_NAMES := $(LWEXT4_SRCS)
# before the images, which need its list of sources
include external/dtc/libfdt/Makefile.libfdt
# it has a rule, which would otherwise be what a bare `make` builds
.DEFAULT_GOAL :=
IMG_fdt_SRC := linux.c $(addprefix ../external/dtc/libfdt/,$(LIBFDT_SRCS))

# the .. gets these past build/img/%.o: src/%.c
IMG_ext4_SRC := fs/ext4.c $(addprefix ../external/lwext4/src/,$(LWEXT4_NAMES))
IMG_fat_SRC := fs/fat/ff.c fs/fat/ffsystem.c fs/fat/ffunicode.c fs/fat/diskio.c fs/fat/glue.c
IMG_ahb_SRC := drivers/hollywood_ahb.c
IMG_sffs_SRC := fs/sffs.c
IMG_scfm_SRC := fs/scfm.c
IMG_wfs_SRC := fs/wfs.c
IMG_usb_SRC := usb.c
IMG_usbhcd_SRC := drivers/usb_hcd.c
IMG_usbmsc_SRC := drivers/usb_storage.c
IMG_usbhub_SRC := drivers/usb_hub.c
IMG_usbhid_SRC := drivers/usb_hid.c
IMG_usbbt_SRC := drivers/usb_bluetooth.c
imgObjName = $(patsubst %.S,build/img/%.o,$(patsubst %.c,build/img/%.o,$(1)))
IMG_OBJS := $(foreach i,$(IMAGES),$(call imgObjName,$(IMG_$(i)_SRC)))
# The images which don't export anything get compiled a second time, with LTO,
# for their own link; the main binary takes its half from the plain objects.
imgLinkObjName = $(if $(filter $(1),$(IMG_EXPORTS)),$(call imgObjName,$(IMG_$(1)_SRC)),$(patsubst %.S,build/img/%.o,$(patsubst %.c,build/lto/src/%.o,$(IMG_$(1)_SRC))))
IMG_LINK_OBJS := $(foreach i,$(IMAGES),$(call imgLinkObjName,$(i)))
IMG_LTO_OBJS := $(filter build/lto/%,$(IMG_LINK_OBJS))

# generated at parse time, rewritten only if they change
IMG_IDS_H := build/gen/npll/imgids.h
IMG_PARTS_LD := build/gen/imgparts.ld
comma := ,
imgIdsContent = /* NPLL - generated by the Makefile, one id per loadable image */\n\#ifndef _IMGIDS_H\n\#define _IMGIDS_H\n\nenum imageId {\n\tIMG_NONE,\n$(foreach i,$(IMAGES),\tIMG_$(i),\n)\tIMG_COUNT\n};\n\n\#define IMG_NAMES \\\n$(foreach i,$(IMAGES),\t"$(i)"$(comma) \\\n)\n\n\#endif\n
imgPartsContent = /* generated by the Makefile */\n$(foreach o,$(IMG_OBJS),.imgparts_$(subst /,_,$(o)) 0x0 (NOLOAD) : {\n\tKEEP(*$(o)(.text .text.* .rodata .rodata.[!s]* .rodata.s[!t]* .rodata.st[!r]* .data .data.* .bss .bss.* .sdata .sdata.* .sdata2 .sdata2.* .sbss .sbss.* COMMON))\n} :NONE\n/DISCARD/ : {\n\t*$(o)(.fixup)\n}\n)
$(shell mkdir -p build/gen/npll && printf '$(imgIdsContent)' > $(IMG_IDS_H).new && (cmp -s $(IMG_IDS_H).new $(IMG_IDS_H) && rm $(IMG_IDS_H).new || mv $(IMG_IDS_H).new $(IMG_IDS_H)))
$(shell printf '$(imgPartsContent)' > $(IMG_PARTS_LD).new && (cmp -s $(IMG_PARTS_LD).new $(IMG_PARTS_LD) && rm $(IMG_PARTS_LD).new || mv $(IMG_PARTS_LD).new $(IMG_PARTS_LD)))

# rewritten only if it changes, so that switching modes rebuilds everything
EMBEDDED_STAMP := build/gen/embedded.stamp
$(shell printf '%s\n' '$(if $(EMBEDDED),$(if $(filter exit,$(EMBEDDED)),exit,config),none)' > $(EMBEDDED_STAMP).new && (cmp -s $(EMBEDDED_STAMP).new $(EMBEDDED_STAMP) && rm $(EMBEDDED_STAMP).new || mv $(EMBEDDED_STAMP).new $(EMBEDDED_STAMP)))
ifneq ($(filter-out exit,$(EMBEDDED)),)
# the config which imgdata.S builds in
EMBEDDED_CFG := build/gen/embedded.cfg
$(shell cmp -s "$(EMBEDDED)" $(EMBEDDED_CFG) || cp "$(EMBEDDED)" $(EMBEDDED_CFG))
endif

OUT_ELF_VIRT := bin/npll_virt.elf
OUT_ELF_VIRT_PHYSENTRY := bin/npll_virt_physentry.elf
OUT_ELF_PHYS := bin/npll_phys.elf
OUT_ELF_VIRTVMA_PHYSLMA_PHYSENTRY := bin/npll_virtvma_physlma_physentry.elf
OUT_ELFS := $(OUT_ELF_VIRT) $(OUT_ELF_VIRT_PHYSENTRY) $(OUT_ELF_VIRTVMA_PHYSLMA_PHYSENTRY)
OUT_DOL := bin/npll.dol
OUT_DOL_VIRT := bin/npll_virt.dol

ifeq ($(OBJCOPY_IS_LLVM),1)
$(warning WARNING: OBJCOPY ($(OBJCOPY)) is llvm-objcopy, which can't produce $(OUT_ELF_PHYS) (needs to shift a linked ELF's VMA). Skipping it. Set OBJCOPY to a GNU objcopy, e.g. powerpc-linux-gnu-objcopy, to build it.)
else
OUT_ELFS += $(OUT_ELF_PHYS)
endif

ifeq ($(BUILD_DOL),0)
all: $(OUT_ELFS)
else
all: $(OUT_ELFS) $(OUT_DOL) $(OUT_DOL_VIRT)
endif


OBJ     := $(patsubst %.S,build/%.o,$(patsubst %.c,build/%.o,$(SOURCE)))

all: bin/armboot.bin

.PHONY: all clean libfdt_clean test-lz4 verify-images

$(OUT_DOL_VIRT): $(OUT_DOL) external/dol-tools/bin/dol-info external/dol-tools/bin/dol-patch
	util/fixup_virt_dol.sh $< $@

$(OUT_DOL): $(OUT_ELF_VIRTVMA_PHYSLMA_PHYSENTRY) external/dol-tools/bin/dol-info external/dol-tools/bin/dol-patch util/fixup_phys_dol.sh
	$(info $s  ELF2DOL $@)
	$(HIDE)$(ELF2DOL) $< $@.tmp
	$(info $s  FIXUP $@ (phys))
	$(HIDE)util/fixup_phys_dol.sh $@.tmp $@
	$(HIDE)rm -f $@.tmp

$(OUT_ELF_VIRT_PHYSENTRY): $(OUT_ELF_VIRT) Makefile
	$(info $s  OBJCOPY $@)
	$(HIDE)$(OBJCOPY) --change-start=-0x80000000 $< $@

$(OUT_ELF_VIRTVMA_PHYSLMA_PHYSENTRY): $(OUT_ELF_VIRT) Makefile
	$(info $s  OBJCOPY $@)
	$(HIDE)$(OBJCOPY) --change-section-lma '*'-0x80000000 --change-start=-0x80000000 $< $@

$(OUT_ELF_PHYS): $(OUT_ELF_VIRT) Makefile
	$(info $s  OBJCOPY $@)
	$(HIDE)$(OBJCOPY) --change-addresses=-0x80000000 $< $@

empty :=
space := $(empty) $(empty)
imgObjs = $(subst $(space),+,$(call imgLinkObjName,$(1)))
IMG_SPECS := $(foreach i,$(IMAGES),build/img/$(i).elf:$(call imgObjs,$(i)))

$(OUT_ELF_VIRT): $(OBJ) $(IMG_OBJS) $(IMG_LTO_OBJS) src/linkerscript.ld src/image.ld src/imgdata.S util/link-images.sh util/imgpack util/verify-relocatable.sh $(IMG_PARTS_LD) $(EMBEDDED_CFG) Makefile
	$(info $s  LD $@)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)CC='$(CC)' IMG_LDFLAGS='$(IMG_LDFLAGS)' NM='$(NM)' ASCFLAGS='$(ASFLAGS) $(CFLAGS)' LDFLAGS_FINAL='$(LDFLAGS_FINAL)' EXPORT_IMAGES='$(IMG_EXPORTS)' LTOFLAGS='$(IMG_LTO_LINKFLAGS)' UNUSED_SYMS='$(IMG_UNUSED_SYMS)' \
		sh util/link-images.sh $@ '$(filter %.o,$(OBJ) $(IMG_OBJS))' '$(LIBS)' $(IMG_SPECS)

# it doesn't understand Clang-generated dynamic sections
ifneq ($(LLVM),1)
	$(HIDE)sh util/verify-relocatable.sh $@ $(READELF) $(NM)
endif
	$(HIDE)nmout=$$($(NM) $@); \
	  start=$$(printf '%s\n' "$$nmout" | awk '$$3=="__reloc_dest_start"{print $$1; exit}'); \
	  end=$$(printf '%s\n' "$$nmout" | awk '$$3=="__sbss_end"{print $$1; exit}'); \
	  if [ -n "$$start" ] && [ -n "$$end" ]; then \
	    used=$$((0x$$end - 0x$$start)); \
	    total=$$((384 * 1024)); \
	    stack=$$((128 * 1024)); \
	    budget=$$((total - stack)); \
	    free=$$((budget - used)); \
	    pct=$$(awk -v u=$$used -v t=$$budget 'BEGIN{printf "%.2f", u*100/t}'); \
	    printf '  NPLL image: %u / %u bytes used (%s%%), %d bytes free\n' $$used $$budget $$pct $$free; \
	    printf '  (budget = %u HIVIRT - %u stack; the linker ASSERT counts the stack)\n' $$total $$stack; \
	  else \
	    echo "  (size report skipped: missing __reloc_dest_start / __sbss_end symbols)"; \
	  fi

build/libc/cc-runtime.o: src/libc/cc-runtime.c
	$(info $s  CC $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -fno-lto -Wno-conversion -Wno-undef -Wno-sign-conversion -o $@ -c $<

# An image's objects are used by two links, with the half which isn't theirs
# thrown away by section name in each.  So, no LTO (the objects have to stay
# real objects), and their .fixup is thrown away in both: it can't be split,
# and the main binary's half is  covered by the list imgpack --corefix builds
# instead.
$(IMG_OBJS): CFLAGS := $(filter-out -flto=auto -mrelocatable,$(CFLAGS)) -fno-lto $(IMG_RELOC_CFLAGS)
$(IMG_LTO_OBJS): CFLAGS := $(filter-out -mrelocatable,$(CFLAGS)) $(IMG_RELOC_CFLAGS)
# code generation flags for the images' own LTO link
IMG_LTO_LINKFLAGS := $(filter -O% -f% -m%,$(filter-out -mrelocatable -mllvm,$(CFLAGS))) $(IMG_RELOC_CFLAGS)

# somebody else's code, which has its own opinions on warnings
$(filter build/img/../external/lwext4/% build/lto/src/../external/lwext4/% build/img/../external/dtc/% build/lto/src/../external/dtc/%,$(IMG_OBJS) $(IMG_LTO_OBJS)): CFLAGS += -Wno-sign-conversion -Wno-int-conversion -Wno-conversion -Wno-shadow -Wno-strict-overflow -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function -Wno-shift-count-overflow -Wno-null-pointer-arithmetic -Wno-null-pointer-subtraction
build/img/fs/fat/ff.o build/lto/src/fs/fat/ff.o: CFLAGS += -Wno-conversion -Wno-sign-conversion -Wno-unused-function

build/img/%.o: src/%.S
	$(info $s  AS(img) $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(ASFLAGS) $(CFLAGS) -o $@ -c $<

build/img/memtrain_blob.o: build/memtrain/payload.bin

build/img/%.o: src/%.c | $(IMG_IDS_H)
	$(info $s  CC(img) $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -o $@ -c $<

build/lto/src/%.o: src/%.c | $(IMG_IDS_H)
	$(info $s  CC(lto) $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -o $@ -c $<

util/imgpack: util/imgpack.c util/lz4enc.h include/npll/imgfmt.h
	$(info $s  HOSTCC    $<)
	$(HIDE)$(HOSTCC) $(HOSTCFLAGS) $< -o $@

$(OBJ): | $(IMG_IDS_H)
$(OBJ) $(IMG_OBJS) $(IMG_LTO_OBJS): $(EMBEDDED_STAMP)

build/%.o: src/%.c
	$(info $s  CC $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -o $@ -c $<

build/%.o: src/%.S
	$(info $s  AS $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(ASFLAGS) $(CFLAGS) -o $@ -c $<

# MEM1 suspend training, a standalone program which runs from MEM2, embedded as a blob
MEMTRAIN_SRCS := src/memtrain/start.S src/memtrain/main.c src/memtrain/solver.c
MEMTRAIN_HDRS := src/memtrain/solver.h src/memtrain/result.h external/mini/recovery.h include/npll/cpu.h
ifeq ($(LLVM),1)
# -fno-builtin already stops loops becoming mem* calls, and there is no sdata
MEMTRAIN_COMPILER_CFLAGS :=
else
# start.S never sets up r13/r2, and our memset/memcpy mustn't become self-calls
MEMTRAIN_COMPILER_CFLAGS := -msdata=none -fno-tree-loop-distribute-patterns
endif
MEMTRAIN_CFLAGS := -mregnames -msoft-float -mcpu=750 -fno-pic -Iinclude -Ibuild/gen -isystem include -Os -ffreestanding -fno-builtin -fno-stack-protector -Wall -Wextra $(MEMTRAIN_COMPILER_CFLAGS)

build/memtrain/payload.elf: $(MEMTRAIN_SRCS) $(MEMTRAIN_HDRS) src/memtrain/payload.ld Makefile | $(IMG_IDS_H)
	$(info $s  LD $@)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(MEMTRAIN_CFLAGS) $(COMPILER_SPECIFIC_LDFLAGS) -nostdlib -nostartfiles -static -Wl,--no-warn-mismatch -T src/memtrain/payload.ld -o $@ $(MEMTRAIN_SRCS) $(LIBS)

build/memtrain/payload.bin: build/memtrain/payload.elf
	$(info $s  OBJCOPY $@)
	$(HIDE)$(OBJCOPY) -O binary $< $@

build/memtrain_blob.o: build/memtrain/payload.bin

# The three MINI roles: 'boot' is what boots us (and what we load for 'minisd' entries), 'self' is what
# we run under, and 'linux' is what stays resident under Linux and anything else which isn't 'minisd'.
# Built side by side, so that each has its own build directory and output binary.
MINI_VARIANTS := boot self linux
MINI_SRCS := $(wildcard external/mini/*.c external/mini/*.h external/mini/*.S external/mini/fatfs/*.c external/mini/fatfs/*.h)

# to make it bail if the user doesn't have MINI pulled
build/mini/%.bin: external/mini/Makefile $(MINI_SRCS)
	$(info $s  MINI $*)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(MAKE) -C external/mini FOR_NPLL=$* BUILDDIR=$(abspath build/mini/$*) ARMBOOT_BIN=$(abspath $@) MAKEOVERRIDES="$(filter-out OBJCOPY=%,$(MAKEOVERRIDES))"

# the ones that only feed bin2c would get deleted as intermediates, and then be rebuilt every time
.SECONDARY: $(MINI_VARIANTS:%=build/mini/%.bin)

# what gets installed as MINI's armboot.bin, we assume that it's what's booting us
bin/armboot.bin: build/mini/boot.bin
	$(info $s  CP $@)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)cp $< $@

external/dol-tools/bin/dol-info: external/dol-tools/Makefile
	$(HIDE)$(MAKE) -C external/dol-tools dol-info CC="$(HOSTCC)" LDFLAGS="$(HOSTLDFLAGS)"
external/dol-tools/bin/dol-patch: external/dol-tools/Makefile
	$(HIDE)$(MAKE) -C external/dol-tools dol-patch CC="$(HOSTCC)" LDFLAGS="$(HOSTLDFLAGS)"

src/armboot_%_bin.c: util/bin2c build/mini/%.bin
	$(info $s  BIN2C $@)
	$(HIDE)util/bin2c $* build/mini/$*.bin

# the headers come out with the sources
src/wii/init.c: $(MINI_VARIANTS:%=src/armboot_%_bin.c)

util/bin2c: util/bin2c.c
	$(HIDE)mkdir -p $(@D)
	$(info $s  HOSTCC    $<)
	$(HIDE)$(HOSTCC) $(HOSTCFLAGS) $< -o $@

# host test of the LZ4 decoder against the encoder in util/lz4enc.h (npll/ only, so the repo's stdint.h etc. don't shadow the host's)
test-lz4: util/lz4test.c util/lz4enc.h src/lz4.c
	$(HIDE)mkdir -p build/hostinc build/host
	$(HIDE)ln -sfn ../../include/npll build/hostinc/npll
	$(HIDE)$(HOSTCC) $(HOSTCFLAGS) -g -fsanitize=address,undefined -Ibuild/hostinc util/lz4test.c src/lz4.c -o build/host/lz4test
	$(HIDE)build/host/lz4test

# the images the loader would make, against linking each one for where it runs
verify-images: $(OUT_ELF_VIRT)
	$(HIDE)mkdir -p build/hostinc && ln -sfn ../../include/npll build/hostinc/npll
	$(HIDE)EXPORT_IMAGES='$(IMG_EXPORTS)' HOSTCC='$(HOSTCC)' CC='$(CC) $(COMPILER_SPECIFIC_LDFLAGS)' NM='$(NM)' OBJCOPY='$(OBJCOPY)' sh util/verify-images.sh $(OUT_ELF_VIRT) $(foreach i,$(IMAGES),$(i):$(call imgObjs,$(i)))

clean:
	rm -rf bin build util/bin2c util/imgpack
	$(MAKE) -C external/mini clean
	$(MAKE) -C external/dol-tools clean
