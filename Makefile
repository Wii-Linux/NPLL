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
COMPILER_SPECIFIC_CFLAGS := -Wshift-overflow
ifneq ($(LLD),)
COMPILER_SPECIFIC_LDFLAGS := --ld-path=$(LLD)
else
COMPILER_SPECIFIC_LDFLAGS :=
endif
else
COMPILER_SPECIFIC_CFLAGS := -meabi -Wshift-overflow=2 -msdata=none -mrelocatable
COMPILER_SPECIFIC_LDFLAGS :=
endif
# NPLL doesn't save FP state yet, even though Gekko/Broadway/Espresso all have hardware FPUs
CFLAGS  := -mregnames -msoft-float -mcpu=750 -Iinclude -isystem external/dtc/libfdt -isystem external/lwext4/include -ggdb3 -nostdinc -ffreestanding -fno-omit-frame-pointer '-DVERSION="$(VERSION)"' -D__BSD_VISIBLE=1
ifeq ($(TRACE),1)
CFLAGS  += -DDO_TRACE
endif
# no UI, only logs
ifeq ($(LOGS_ONLY),1)
CFLAGS  += -DDEBUG_ONLY_LOGS
endif
CFLAGS  += -Os -flto=auto -ffunction-sections -fdata-sections -fno-stack-protector -Wall -Wextra -Wformat=2 -Wconversion -Wsign-conversion -Wshadow -Wundef -Wstrict-overflow=5 -Wtype-limits $(COMPILER_SPECIFIC_CFLAGS)
LDFLAGS := $(COMPILER_SPECIFIC_LDFLAGS) -nostdlib -nostartfiles -Wl,-no-pie,--no-warn-mismatch -ffreestanding
ifeq ($(LLVM),1)
LDFLAGS_TMP_OBJ := $(LDFLAGS)
else
LDFLAGS_TMP_OBJ := $(COMPILER_SPECIFIC_LDFLAGS)
endif
LDFLAGS_FINAL := $(CFLAGS) -g0 $(LDFLAGS) -Wl,--gc-sections

# The fixed-address bootstrap deliberately uses absolute linker symbols while
# it copies and fixes the relocatable runtime image.
build/bs1.o build/entry.o: CFLAGS := $(filter-out -mrelocatable,$(CFLAGS))

# Bootstrap
SOURCE  := bs1.S entry.S gamecube/init.c wii/memtrain.c memtrain_blob.S wii/init.c wii/ios_ipc.c wii/ios_es.c wii/ios_fs.c wii/ioshax.c wii/mini_ipc.c wiiu/init.c init.c tiny_usbgecko.c platOps_debug.c
# CPU plumbing
SOURCE  += cpu_asm.S exception_entry.S irq_asm.S thread_asm.S cpu.c exception.c irq.c
# Core subsystems
SOURCE  += allocator.c timer.c panic.c drivers.c i2c.c usb.c output.c main.c menu.c sysinfo.c tools.c video.c input.c elf.c elf_asm.S linux.c dol.c log.c cleanup.c config.c wiimote_pairing.c wii_configs.c
SOURCE  += block.c partition.c fs.c iostats.c
# libc, compiler support, etc
SOURCE  += libc/printf.c libc/output.c libc/string.c libc/ctype.c libc/stdlib.c libc/string_asm.S libc/cc-runtime.c stack_protector.c font.c armboot_boot_bin.c armboot_self_bin.c armboot_linux_bin.c
# Bus drivers
SOURCE  += drivers/exi.c drivers/rtc.c drivers/hollywood_gpio_i2c.c drivers/bollywood_i2c.c drivers/usb_hcd.c drivers/usb_hub.c
# Video / Output drivers
SOURCE  += drivers/vi.c drivers/latte_framebuffer.c drivers/usbgecko.c
# Storage drivers
# NAND must init before SDMMC: on Wii U the eMMC (MLC) WFS reads through the
# SCFM overlay, which nandInit() loads from the SLC. Both are DRIVER_TYPE_BLOCK
# and BLOCK is the last init pass, so a NEED_DEP gate could never retry —
# ordering is enforced here by link order instead.
SOURCE  += drivers/hollywood_nand.c drivers/hollywood_sdmmc.c drivers/sdgecko.c drivers/sdmmc/mmc.c drivers/sdmmc/sdhc.c drivers/sdmmc/sdspi.c drivers/di.c drivers/usb_storage.c
# Input Drivers
SOURCE  += drivers/hollywood_gpio.c drivers/si.c drivers/reset_switch.c drivers/usb_hid.c drivers/usb_bluetooth.c drivers/wiiu_smc.c
# Misc Drivers
SOURCE  += drivers/hollywood_aes.c drivers/hollywood_sha1.c drivers/hollywood_otp.c drivers/seeprom.c drivers/hollywood_ahb.c
# Filesystems
SOURCE  += fs/sffs.c fs/iso9660.c fs/ext4.c fs/wfs.c fs/scfm.c
FAT_SOURCE := fs/fat/ff.c fs/fat/ffsystem.c fs/fat/ffunicode.c fs/fat/diskio.c fs/fat/glue.c
FAT_EXPORTS := FS_FAT FS_exFAT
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

# need to put this before the libfdt include
ifeq ($(BUILD_DOL),0)
all: $(OUT_ELFS)
else
all: $(OUT_ELFS) $(OUT_DOL) $(OUT_DOL_VIRT)
endif


include external/dtc/libfdt/Makefile.libfdt
# clean up
LIBFDT_COMBINED := build/libfdt.o
LIBFDT_OBJS := $(patsubst %.o,build/libfdt/%.o,$(LIBFDT_OBJS))
LIBFDT_SRCS := $(patsubst %.c,external/dtc/libfdt/%.c,$(LIBFDT_SRCS))

include external/lwext4/Makefile.npll
LWEXT4_COMBINED := build/lwext4.o
LWEXT4_OBJS := $(patsubst %.c,build/lwext4/%.o,$(LWEXT4_SRCS))
LWEXT4_SRCS := $(patsubst %.c,external/lwext4/src/%.c,$(LWEXT4_SRCS))

OBJ     := $(patsubst %.S,build/%.o,$(patsubst %.c,build/%.o,$(SOURCE)))
FAT_OBJ := $(patsubst %.c,build/%.o,$(FAT_SOURCE))
FAT_COMBINED := build/fs/fat/fat.o

all: bin/armboot.bin

.PHONY: all clean libfdt_clean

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

$(OUT_ELF_VIRT): $(OBJ) $(FAT_COMBINED) $(LIBFDT_COMBINED) $(LWEXT4_COMBINED) src/linkerscript.ld util/verify-relocatable.sh Makefile
	$(info $s  LD $@)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(LDFLAGS_FINAL) -T src/linkerscript.ld -o $@ $(filter %.o,$^) $(LIBS)

# it doesn't understand Clang-generated dynamic sections
ifneq ($(LLVM),1)
	$(HIDE)sh util/verify-relocatable.sh $@ $(READELF) $(NM)
endif
	$(HIDE)nmout=$$($(NM) $@); \
	  start=$$(printf '%s\n' "$$nmout" | awk '$$3=="__reloc_dest_start"{print $$1; exit}'); \
	  end=$$(printf '%s\n' "$$nmout" | awk '$$3=="__sbss_end"{print $$1; exit}'); \
	  if [ -n "$$start" ] && [ -n "$$end" ]; then \
	    used=$$((0x$$end - 0x$$start)); \
	    total=$$((768 * 1024)); \
	    stack=$$((128 * 1024)); \
	    budget=$$((total - stack)); \
	    free=$$((budget - used)); \
	    pct=$$(awk -v u=$$used -v t=$$budget 'BEGIN{printf "%.2f", u*100/t}'); \
	    printf '  NPLL image: %u / %u bytes used (%s%%), %d bytes free\n' $$used $$budget $$pct $$free; \
	    printf '  (budget = %u HIVIRT - %u stack; the linker ASSERT counts the stack)\n' $$total $$stack; \
	  else \
	    echo "  (size report skipped: missing __reloc_dest_start / __sbss_end symbols)"; \
	  fi

$(FAT_COMBINED): $(FAT_OBJ)
	$(info $s  LD(r) $@)
	$(HIDE)$(CC) $(CFLAGS) $(LDFLAGS_TMP_OBJ) -nostdlib -nostartfiles -r -o $@ $^
	$(info $s  OBJCOPY $@)
	$(HIDE)$(OBJCOPY) $(addprefix -G ,$(FAT_EXPORTS)) $@

$(LIBFDT_COMBINED): $(LIBFDT_OBJS)
	$(info $s  LD(r) $@)
	$(HIDE)$(CC) $(CFLAGS) $(LDFLAGS_TMP_OBJ) -nostdlib -nostartfiles -r -o $@ $^

$(LWEXT4_COMBINED): $(LWEXT4_OBJS)
	$(info $s  LD(r) $@)
	$(HIDE)$(CC) $(CFLAGS) $(LDFLAGS_TMP_OBJ) -nostdlib -nostartfiles -r -o $@ $^

build/lwext4/%.o: external/lwext4/src/%.c
	$(info $s  CC $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -Wno-sign-conversion -Wno-int-conversion -Wno-conversion -Wno-shadow -Wno-strict-overflow -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function -Wno-shift-count-overflow -Wno-null-pointer-arithmetic -Wno-null-pointer-subtraction -o $@ -c $<

build/libfdt/%.o: external/dtc/libfdt/%.c
	$(info $s  CC $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -Wno-sign-conversion -Wno-int-conversion -Wno-conversion -Wno-strict-overflow -o $@ -c $<

# external files that trigger annoying warnings
build/fs/fat/ff.o: src/fs/fat/ff.c
	$(info $s  CC $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -Wno-conversion -Wno-sign-conversion -Wno-unused-function -o $@ -c $<

build/libc/cc-runtime.o: src/libc/cc-runtime.c
	$(info $s  CC $<)
	$(HIDE)mkdir -p $(@D)
	$(HIDE)$(CC) $(CFLAGS) -fno-lto -Wno-conversion -Wno-undef -Wno-sign-conversion -o $@ -c $<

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
MEMTRAIN_CFLAGS := -mregnames -msoft-float -mcpu=750 -fno-pic -Iinclude -isystem include -Os -ffreestanding -fno-builtin -fno-stack-protector -Wall -Wextra $(MEMTRAIN_COMPILER_CFLAGS)

build/memtrain/payload.elf: $(MEMTRAIN_SRCS) $(MEMTRAIN_HDRS) src/memtrain/payload.ld Makefile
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

clean:
	rm -rf bin build util/bin2c
	$(MAKE) -C external/mini clean
	$(MAKE) -C external/dol-tools clean
