#!/bin/sh
#
# NPLL - check the images in the store against linking them where they run
#
# Copyright (C) 2026 Techflash
#
# What the loader makes of an image (decompress, patch everything imgpack
# listed) has to be the same bytes as linking that image for the address it
# runs at, against the symbols of the main binary and the images it uses, moved
# to where those are.  Anything imgpack missed shows up as a difference.
#
# Environment: CC NM OBJCOPY EXPORT_IMAGES
# Usage: verify-images.sh main.elf [image-name:object ...]

set -e

main=$1
shift

mkdir -p build/verify
$HOSTCC -O1 -Ibuild/hostinc util/imgdump.c src/lz4.c -o build/verify/imgdump

bias=$($NM $main | awk '$3 == "__reloc_mem1_bias" { print $1 }')
python3 - "$bias" <<'PY'
import re, sys
bias = int(sys.argv[1], 16)
with open('build/verify/shifted_syms.ld', 'w') as out:
    for l in open('build/gen/core_syms.ld'):
        m = re.match(r'(\w+) = 0x([0-9a-f]+);', l)
        if m:
            out.write('%s = 0x%x;\n' % (m.group(1), (int(m.group(2), 16) + bias) & 0xffffffff))
PY
# each image moves by its own amount (the same as in imgdump.c), and its symbols with it
python3 - "$bias" <<'PY'
import re, struct, sys
bias = int(sys.argv[1], 16)
d = open('build/imgdesc.bin', 'rb').read()
ranges = []
for i in range(len(d) // 36):
    _, _, _, isz, _, bss, slot = struct.unpack('>4sIIIIII', d[i * 36:i * 36 + 28])
    if isz:
        ranges.append((slot, slot + isz + bss, i + 1))
with open('build/verify/shifted_img_syms.ld', 'w') as out:
    for l in open('build/gen/img_syms.ld'):
        m = re.match(r'(\w+) = 0x([0-9a-f]+);', l)
        if m:
            v = int(m.group(2), 16)
            n = next(n for s, e, n in ranges if s <= v < e)
            out.write('%s = 0x%x;\n' % (m.group(1), (v + bias - 0x10000 * n) & 0xffffffff))
PY
sed -e 's#build/gen/core_syms.ld#build/verify/shifted_syms.ld#' -e 's#build/gen/img_syms.ld#build/verify/shifted_img_syms.ld#' src/image.ld > build/verify/image.ld

i=0
status=0
for spec in "$@"; do
	name=${spec%%:*}
	obj=$(echo "${spec#*:}" | tr + " ")
	# however link-images linked it
	gc=$(cat build/img/$name.ldflags)
	slot=$($NM build/img/$name.elf | awk '$3 == "__image_start" { print $1 }')
	build/verify/imgdump build/imgstore.bin build/imgdesc.bin $i $bias > build/verify/$name.loaded
	$CC -nostdlib -nostartfiles -Wl,--no-warn-mismatch $gc -Wl,--defsym,__slot=$(printf '0x%x' $((0x$slot + 0x$bias - 0x10000 * (i + 1)))) -T build/verify/image.ld -o build/verify/$name.elf $obj
	$OBJCOPY -O binary --only-section=.text --only-section=.rodata --only-section=.data --only-section=.got2 build/verify/$name.elf build/verify/$name.direct
	if cmp -s build/verify/$name.loaded build/verify/$name.direct; then
		echo "  image $name: ok"
	else
		echo "  image $name: DIFFERS from a direct link at its runtime address" >&2
		status=1
	fi
	i=$((i + 1))
done
exit $status
