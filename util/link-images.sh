#!/bin/sh
#
# NPLL - link the main binary together with its loadable images
#
# Copyright (C) 2026 Techflash
#
# The main binary needs the images' data (the store, the descriptor table, the
# extra fixup list), and the images need the main binary's symbols, so:
#   1. link the main binary with placeholders of the final size,
#   2. link each image at its slot, against that,
#   3. pack them, and
#   4. link the main binary again, with the real data.
# Nothing in the main binary moves between 1 and 4 (the store is its last
# section, the tables have a fixed size), which is checked.
#
# Environment: CC IMG_LDFLAGS NM ASCFLAGS LDFLAGS_FINAL EXPORT_IMAGES LTOFLAGS UNUSED_SYMS
# Usage: link-images.sh out.elf "objects" "libs" [image.elf:object ...]

set -e

out=$1
objs=$2
libs=$3
shift 3

imgConst() {
	awk -v n="$1" '$1 == "#define" && $2 == n { print $3 }' include/npll/imgfmt.h
}
IMG_MAX=$(imgConst IMG_MAX)
COREFIX_MAX=$(imgConst COREFIX_MAX)
IMG_DESC_SIZE=$(imgConst IMG_DESC_SIZE)

mkdir -p build/pass1 build/img build/gen
: > build/gen/undef_syms.ld

# 1. placeholders, the right size
head -c $((4 + COREFIX_MAX * 4)) /dev/zero > build/corefix.bin
head -c $((IMG_MAX * IMG_DESC_SIZE)) /dev/zero > build/imgdesc.bin
head -c 32 /dev/zero > build/imgstore.bin
$CC $ASCFLAGS -c src/imgdata.S -o build/pass1/imgdata.o
# (what the images' halves refer to is allowed to be missing here, see below)
$CC $LDFLAGS_FINAL -Wl,-q -Wl,--unresolved-symbols=ignore-all -T src/linkerscript.ld -o build/pass1.elf $objs build/pass1/imgdata.o $libs

# The images' objects refer to things which are never there (what their own link gets rid of by only
# keeping what its entry points use), and which show up as undefined in the main binary's too.
# Only the ones known to be like that: anything else is missing for real, and must not quietly become 0.
missing=
for s in $($NM -u build/pass1.elf | awk '$1 == "U" { print $2 }'); do
	case " $UNUSED_SYMS " in
	*" $s "*) ;;
	*) missing="$missing $s" ;;
	esac
done
if [ -n "$missing" ]; then
	echo "link-images: undefined symbols:$missing" >&2
	exit 1
fi
$NM -u build/pass1.elf | awk '{ printf "%s = 0;\n", $2 }' > build/gen/undef_syms.ld

# what an image may refer to: the real symbols of the main binary
$NM build/pass1.elf | awk '$2 ~ /^[ABDRTVW]$/ && $1 >= "80000000" && $3 ~ /^[A-Za-z_][A-Za-z0-9_]*$/ { printf "%s = 0x%s;\n", $3, $1 }' > build/gen/core_syms.ld

sym() {
	$NM "$1" | awk -v n="$2" '$3 == n { print "0x" $1; exit }'
}

# 2. images, linked one after the other; those which export their symbols make them available to the rest
: > build/gen/img_syms.ld
base=$(( $(sym build/pass1.elf __img_base) ))
specs=
for spec in "$@"; do
	elf=${spec%%:*}
	obj=$(echo "${spec#*:}" | tr + " ")

	# only what the image's entry points reach: the objects have their own halves of the unused parts
	# (the ones other images use have to keep everything they have)
	name=${elf##*/}
	name=${name%.elf}
	case " $EXPORT_IMAGES " in
	*" $name "*) gc= ;;
	*)
		gc="$LTOFLAGS -Wl,--gc-sections"
		# LTO has to know what the main binary's half shares with us: left to
		# itself it would treat those as ours alone, and could drop writes to them
		plain=$(echo "$obj" | sed 's#build/lto/src/#build/img/#g')
		gc="$gc $($NM --defined-only $plain | awk 'FILENAME == "build/gen/core_syms.ld" { sub(/ =.*/, ""); core[$0] = 1; next }
			$2 ~ /^[BCDRTVW]$/ && ($3 in core) { printf "-Wl,-u,%s ", $3 }' build/gen/core_syms.ld -)"
		;;
	esac
	echo "$gc" > build/img/$name.ldflags
	$CC $IMG_LDFLAGS -nostdlib -nostartfiles -Wl,--no-warn-mismatch -Wl,-q $gc -Wl,--defsym,__slot=$base -T src/image.ld -o "$elf" $obj
	base=$(( ($(sym "$elf" __image_bss_end) + 31) & ~31 ))
	case " $EXPORT_IMAGES " in
	*" $name "*)
		# only what the image defines itself: not what it was given from the main binary, and not its own layout
		$NM "$elf" | awk 'FILENAME == "build/gen/core_syms.ld" { sub(/ =.*/, ""); skip[$0] = 1; next }
			$2 ~ /^[ABDRTVW]$/ && $1 >= "80000000" && $3 ~ /^[A-Za-z_][A-Za-z0-9_]*$/ && !($3 in skip) && $3 != "__slot" && $3 !~ /^__image_/ { printf "%s = 0x%s;\n", $3, $1 }' build/gen/core_syms.ld - >> build/gen/img_syms.ld
		;;
	esac
	specs="$specs $elf"
done

# 3.
util/imgpack -o build/imgstore.bin -d build/imgdesc.bin $specs
util/imgpack --corefix build/pass1.elf -o build/corefix.bin

# 4.
$CC $ASCFLAGS -c src/imgdata.S -o build/imgdata.o
$CC $LDFLAGS_FINAL -T src/linkerscript.ld -o "$out" $objs build/imgdata.o $libs

# nothing may have moved
# (global symbols only, the others are compiler and assembler bookkeeping)
$NM build/pass1.elf | awk '$2 ~ /^[A-Z]$/ && $2 != "U" && $1 != "00000000" && $3 != "__imgstore_end"' | sort > build/pass1.nm
$NM "$out" | awk '$2 ~ /^[A-Z]$/ && $2 != "U" && $1 != "00000000" && $3 != "__imgstore_end"' | sort > build/final.nm
if ! cmp -s build/pass1.nm build/final.nm; then
	echo "link-images: the main binary changed layout between passes:" >&2
	diff build/pass1.nm build/final.nm | head -20 >&2
	exit 1
fi
