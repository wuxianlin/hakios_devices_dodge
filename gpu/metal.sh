#!/bin/bash
# The Metal plug-in for iOS 26/27 over the AIR library, arm64e, into $OBJ (darwin/userland/env.sh): $OBJ/DarwinMetal, the
# executable of DarwinMetal.bundle, which root26-darwin.sh puts into the small image as /darwin/lib/DarwinMetal.bundle
# and the system image links into /System/Library/Extensions (mkimage26.py). Metal loads it in every program that asks for
# a device once the kernel names it (boot-arg metal=1).
#
# It is K90's Metal driver (METAL_AIR_SRC: tools/userland-driver of K90's kernel repository, brought over and renamed
# by stage-k90.py), the driver that draws K90's iOS 26.6.2 desktop: annibalemetal.m with its .inc files and
# annibaledrawable.m, compiled as K90 compiles them (its userland/compile_targets.py: -O1 -fno-objc-arc, Foundation,
# IOKit, Metal, -lobjc; the file names are K90's). Unlike components/metal/plugin it has no command generation of its
# own: it opens DarwinGPU itself and dlopens libdarwin-air.dylib by name, /darwin/lib/libdarwin-air.dylib
# (components/metal/tools/mk-mesa-air-linux.sh), which turns Metal's AIR into Adreno commands. Nothing of Mesa is
# linked here, and the two must be a pair: the driver calls the rwa_* of its own AIR sources (tools/mesa/air/air_metal.h),
# and the common tree's first-generation libdarwin-air does not have all of them. K90's driver has no process gate: every
# program that asks for a device gets this one.
#
# Darwin 27: K90's driver answers -targetDeviceInfo and has no -targetDeviceArchitecture, the first thing the common
# tree's docs list under "What iOS 27 asked that 16.5 had not" (Documentation/metal-plugin.md: Metal's loader asserts on
# nil). The answer that was found to work is in components/metal/src/metal_driver.m, -targetDeviceArchitecture: Metal's
# own MTLTargetDeviceArchitecture of cpu type 0, so that no precompiled slice is taken and every pipeline is compiled
# from its AIR. It is not in this driver; until it is, the plug-in is K90's as it runs on 26.6.2.
#
# Like the other libraries: pacstrip, then ldid; root26-darwin.sh signs it ad hoc with the rest. The bundle's Info.plist
# is the common tree's components/metal/plugin/plugin/DarwinMetal.plist (root26-darwin.sh), which says what K90's own
# plist says (stage-k90.py --ck compares the two), so nothing of the plist is built here.
set -e
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)                 # this directory: gpu/
TREE=${TREE:-$HERE/../build/hakios-xnu-kernel}   # the kernel tree (kernel/apply.sh makes it there), whose darwin/userland/env.sh is the build's
# shellcheck source=env.sh
# (DARWIN_ENV: a file with env.sh's names for a build that may write nowhere but $OBJ)
source "${DARWIN_ENV:-$TREE/darwin/userland/env.sh}"
SRC=${METAL_AIR_SRC:-$HERE/air-driver}
for f in annibalemetal.m annibaledrawable.m; do
	[ -f "$SRC/$f" ] || { echo "metal.sh: $SRC/$f is missing (METAL_AIR_SRC=)"; exit 1; }
done
mkdir -p "$OBJ"
# K90 compiles its driver against the iOS 26 SDK. Two declarations of it are all the driver needs beyond the 16.5
# SDK's (it fails on exactly those two, and on nothing else): port/metal-sdk-compat.h carries them, worded as
# Apple's headers, and is included first only when the SDK at hand does not have the class.
COMPAT=()
if ! grep -q MTLResidencySetDescriptor "$SDK/System/Library/Frameworks/Metal.framework/Headers/MTLResidencySet.h" 2> /dev/null; then
	[ -f "$SRC/port/metal-sdk-compat.h" ] || { echo "metal.sh: $SDK has no MTLResidencySetDescriptor and $SRC/port/metal-sdk-compat.h is not there"; exit 1; }
	COMPAT=(-include "$SRC/port/metal-sdk-compat.h")
fi
# shellcheck disable=SC2086  # (DYN is a list of words)
$DYN -bundle -fno-objc-arc -framework Foundation -framework IOKit -framework Metal -lobjc "${COMPAT[@]}" \
	-o "$OBJ/DarwinMetal" "$SRC/annibalemetal.m" "$SRC/annibaledrawable.m"
pac_strip "$OBJ/DarwinMetal"
"$LDID" -S "$OBJ/DarwinMetal"
cp "$SRC/DarwinMetal.plist" "$OBJ/DarwinMetal.plist"
if [ "$(uname -s)" = Darwin ]; then SIZE=$(stat -f %z "$OBJ/DarwinMetal"); else SIZE=$(stat -c %s "$OBJ/DarwinMetal"); fi
echo "  DarwinMetal (K90's driver over libdarwin-air): $(file -b "$OBJ/DarwinMetal" | cut -c1-60), $SIZE bytes"
