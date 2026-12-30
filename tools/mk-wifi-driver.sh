#!/bin/bash
# mk-wifi-driver.sh: the Wi-Fi driver's object for this phone, for the kernel tree at build/hakios-xnu-kernel (the darwin branch).  Linux's ath12k as this repository
# carries it (wifi/ath12k/src/ath12k: Qualcomm's own, for its "icnss" kin -- from ios-dodge's port, with thanks), unmodified, on
# the kernel's layer for Linux drivers (the tree's kernel/lx: FreeBSD's LinuxKPI headers with its patches on
# top, and kernel/lx/src), and the pieces of that layer that are ath12k's (wifi/ath12k/wifi/lx12). Tied into one object
# that shows nothing but its entry points; the kernel links it when it is there (kernel/build.sh: ATH12K_OBJECT,
# when build/hakios-xnu-kernel is the tree).
#
#   tools/mk-wifi-driver.sh       run where the kernel is built (the build container)
#
# What comes out, in $XNUDEPS/build/ath12k (beside the kernel's tree, kernel/env.sh):
#   src/ath12k/         the driver's files, a copy of wifi/ath12k/src/ath12k (wifi/ath12k/lx12/fixup.py changes the copy)
#   freebsd/sys/        FreeBSD's, patched (the kernel's kernel/lx/patches, then wifi/lx12/fixup.py)
#   out/ath12k.o        the object for the kernel          out/stubs.txt   what is not there yet
# Needs on this machine: curl, tar, xz, sha256sum, patch, awk, clang, llvm-nm, llvm-size, and the kernel's linker
# ($XNUDEPS/host/bin/ld64: kernel/build.sh first). FreeBSD's archive is 253 MB and is kept.
#
# (the "main" branch of this repository has its own build of the same driver for the common kernel tree's
# layer; this is the one for the darwin tree's kernel/lx, which is the same layer under its new name.)
set -e
FREEBSD=15.1
FREEBSD_SHA256=cf5762da53fd52e1eaf0f9ceee9bf58cbe314c821031d0d9ffa76823185a89e1
HERE=$(cd "$(dirname "$0")/.." && pwd)
HAKIOS=${HAKIOS:-$HERE/build/hakios-xnu-kernel}   # (kernel/apply.sh makes the tree there)
A12=$HERE/wifi/ath12k
W=$HAKIOS/kernel/lx
# shellcheck source=../hakios-xnu-kernel-common/kernel/env.sh
source "$HAKIOS/kernel/env.sh"
B=$XNUDEPS/build/ath12k
mkdir -p "$B"
cd "$B"

# --- the driver's files: the repository's, copied (the copy is what fixup.py changes)
if [ "$(cat src/.release 2>/dev/null)" != "$(cd "$A12/src/ath12k" && find . -type f | sort | xargs sha256sum | sha256sum | cut -d' ' -f1)" ]; then
	rm -rf src
	mkdir -p src/ath12k
	cp -r "$A12"/src/ath12k/. src/ath12k/
	(cd "$A12/src/ath12k" && find . -type f | sort | xargs sha256sum | sha256sum | cut -d' ' -f1) > src/.release
fi

FSYS="compat/linuxkpi sys arm64/include net net80211 netinet netinet6 vm kern tools libkern ddb
	security fs/pseudofs crypto opencrypto geom bsm isa cam rpc xdr x86/include ofed/include
	dev/pci dev/ofw dev/fdt dev/acpica dev/usb dev/iicbus dev/backlight
	contrib/ck/include contrib/dev/acpica/include contrib/libnv"
PATCHES=$(cat "$W"/patches/*.patch "$A12"/lx12/fixup.py 2>/dev/null | sha256sum | cut -d' ' -f1)
if [ "$(cat freebsd/.release 2>/dev/null)" != "$FREEBSD $FREEBSD_SHA256 $PATCHES" ]; then
	[ -f freebsd-$FREEBSD-src.txz ] || curl -sL --fail -o freebsd-$FREEBSD-src.txz \
		https://download.freebsd.org/releases/amd64/$FREEBSD-RELEASE/src.txz
	echo "$FREEBSD_SHA256  freebsd-$FREEBSD-src.txz" | sha256sum -c --quiet
	rm -rf freebsd gen obj
	mkdir freebsd
	tar xJf freebsd-$FREEBSD-src.txz -C freebsd --strip-components=2 usr/src/COPYRIGHT \
		$(for d in $FSYS; do echo usr/src/sys/$d; done)
	for p in "$W"/patches/*.patch; do
		[ -f "$p" ] && patch -s --no-backup-if-mismatch -d freebsd -p1 < "$p"
	done
	echo "$FREEBSD $FREEBSD_SHA256 $PATCHES" > freebsd/.release
fi
python3 "$A12"/lx12/fixup.py "$B/freebsd/sys" "$B/src/ath12k" "$A12/linuxref/include"
S=$B/freebsd/sys

if [ ! -d gen ]; then
	mkdir gen
	(
		cd gen
		ln -s $S/arm64/include machine
		for m in kern/device_if.m kern/bus_if.m dev/pci/pci_if.m dev/pci/pci_iov_if.m dev/pci/pcib_if.m \
			dev/iicbus/iicbus_if.m dev/iicbus/iicbb_if.m dev/backlight/backlight_if.m dev/usb/usb_if.m \
			dev/ofw/ofw_bus_if.m; do
			awk -f $S/tools/makeobjops.awk $S/$m -h
		done
		for o in h p q; do awk -f $S/tools/vnode_if.awk $S/kern/vnode_if.src -$o; done
		for o in $(grep -rhoE "opt_[a-z0-9_]+\.h" $S | sort -u) lkpi_iic_if.h; do : > $o; done
		printf '#define INET 1\n#define INET6 1\n' > opt_inet.h
		printf '#define INET6 1\n' > opt_inet6.h
		printf '#define SMP 1\n' > opt_global.h
	)
fi

DRIVER="core hal wmi mac reg htc qmi dp dp_tx dp_rx dp_htt dp_peer debug ce peer dbring dp_mon fw p2p
	wifi7/core wifi7/hw wifi7/hal wifi7/hal_qcc2072 wifi7/hal_wcn7850 wifi7/hal_qcn9274 wifi7/hal_rx wifi7/hal_tx
	wifi7/dp wifi7/dp_rx wifi7/dp_tx wifi7/dp_mon wifi7/ce wifi7/wmi"
export IPHONEOS_DEPLOYMENT_TARGET=16.5
CC="clang -target arm64-apple-ios16.5"
LD=$XNUDEPS/host/bin/ld64
CFLAGS="-mkernel -mgeneral-regs-only -fno-builtin -fno-common -ffreestanding -fno-strict-aliasing
	-funsigned-char -nostdinc -std=gnu17 -O2 -g -w
	-D__FreeBSD__=15 -D_KERNEL -DKLD_MODULE -DHAVE_KERNEL_OPTION_HEADERS -include opt_global.h
	-I$A12/lx12/include -I$W/include -Igen -I$S -I$S/contrib/ck/include
	-I$S/compat/linuxkpi/common/include -I$S/compat/linuxkpi/dummy/include
	-include $S/compat/linuxkpi/common/include/linux/kconfig.h -DLINUXKPI_VERSION=70000"
DFLAGS="-Isrc/ath12k -Isrc -include $W/include/lx_prelude.h -include lx12_prelude.h -DCONFIG_ATH12K_DEBUG
	-DKBUILD_MODNAME=\"ath12k\""
# two headers are the kernel's: what it offers this object (kernel/lx/include/lx_os.h), and its QMI helpers
# (kernel/lx/include/linux/soc/qcom/qmi.h)
for h in lx qmi; do
	[ -f "$XNU_SRC/bsd/sys/board/$h.h" ] || { echo "mk-wifi-driver.sh: the kernel tree has no bsd/sys/board/$h.h (kernel/build.sh first)" >&2; exit 1; }
done
DFLAGS="$DFLAGS -DLX_DARWIN_LX_H=\"$XNU_SRC/bsd/sys/board/lx.h\" -DLX_DARWIN_QMI_H=\"$XNU_SRC/bsd/sys/board/qmi.h\""
mkdir -p obj out
rm -f obj/*.err
# Dependency files contain absolute include paths. A copied checkout must not reuse objects compiled against its
# source directory of origin.
BUILD_CONTEXT=$(printf '%s\n' "$B" "$CC" "$CFLAGS" "$DFLAGS" "$BUILD_CONTEXT_EXTRA" | sha256sum | cut -d' ' -f1)
CACHE_VALID=0
[ "$(cat obj/.build-context 2>/dev/null)" != "$BUILD_CONTEXT" ] || CACHE_VALID=1
compile() {
	local src=$1 obj=$2
	shift 2
	if [ "$CACHE_VALID" = 1 ] && [ -f "$obj" ] && [ "$obj" -nt "$src" ] && [ -f "$obj.d" ] && [ -z "$(find $(sed -e 's/^[^:]*://' -e 's/\\$//' "$obj.d") "$0" -newer "$obj" 2>/dev/null | head -1)" ]; then
		return
	fi
	$CC $CFLAGS "$@" -MMD -MF "$obj.d" -c "$src" -o "$obj" 2> "$obj.err" || rm -f "$obj"
}
# (the darwin tree's layer is lx_80211.c, lx_base.c, lx_mlme.c, lx_sta.c and lx_wpa.c, with lx_bus.c for a radio on the SoC's own
# bus: the two of wifi/lx12 take lx_bus.c's place for the radio on PCIe)
LXSRC="$W/src/lx_base.c $W/src/lx_80211.c $W/src/lx_mlme.c $W/src/lx_sta.c $W/src/lx_wpa.c $A12/lx12/src/lx12_bus.c $A12/lx12/src/lx12_glue.c"
for f in $DRIVER; do compile src/ath12k/$f.c obj/ath12k_$(echo $f | tr / _).o $DFLAGS & done
for f in $LXSRC; do compile "$f" obj/lx_$(basename "$f" .c).o $DFLAGS -I$W/src & done
wait
bad=
for f in obj/*.err; do
	[ -s "$f" ] && [ ! -f "${f%.err}" ] && { echo "--- $(basename "$f" .o.err)"; grep -m6 -A3 "error:" "$f"; bad=1; }
done
[ -z "$bad" ] || exit 1
printf '%s\n' "$BUILD_CONTEXT" > obj/.build-context
OBJECTS=$(for f in $DRIVER; do echo obj/ath12k_$(echo $f | tr / _).o; done; for f in $LXSRC; do echo obj/lx_$(basename "$f" .c).o; done)

# --- tied into one object: what it still wants is a call of the kernel's (board/lx.h, the QMI helpers, the handful of C
# library functions XNU has under the same names), a function of a part of the driver that is not built, or a mistake. The
# second kind gets a stub each that says its name and answers 0; anything else ends the build.
KERNEL="memcmp memcpy memmove memset strcmp strncmp strlen strchr strrchr strlcpy strlcat bzero
	snprintf vsnprintf __stack_chk_fail __stack_chk_guard"
$LD -r -arch arm64 $OBJECTS -o out/all.o 2> out/ld.err || { cat out/ld.err; exit 1; }
llvm-nm -u --format=just-symbols out/all.o | sed 's/^_//' | sort > out/undefined.txt
: > out/stubs.txt
: > out/stubs.s
missing=
for s in $(cat out/undefined.txt); do
	case " $(echo $KERNEL) " in *" $s "*) continue ;; esac
	case $s in
	lx_os_*|qmi_*|darwin_qmi_*|section\$*) continue ;;
	ath12k_*|__ath12k_*) ;;
	*) echo "mk-wifi-driver.sh: nothing defines $s" >&2; missing=1; continue ;;
	esac
	echo $s >> out/stubs.txt
	printf '\t.globl _%s\n_%s:\n\tadrp x0, 1f@PAGE\n\tadd x0, x0, 1f@PAGEOFF\n\tb _lx_stub\n\t.cstring\n1:\t.asciz "%s"\n\t.text\n\t.p2align 2\n' \
		$s $s $s >> out/stubs.s
done
[ -z "$missing" ] || exit 1
$CC -c out/stubs.s -o out/stubs.o
printf '_lx_prepare\n_lx_start\n_lx_stop\n_lx_transmit\n' > out/exported.txt
$LD -r -arch arm64 -exported_symbols_list out/exported.txt out/all.o out/stubs.o -o out/ath12k.o 2> out/ld.err ||
	{ cat out/ld.err; exit 1; }
rm -f out/all.o
echo "mk-wifi-driver.sh: out/ath12k.o: $(llvm-size out/ath12k.o | awk 'NR == 2 { print $1 + $2 }') bytes of code and data from" \
	"$(echo $DRIVER | wc -w) of the driver's files; $(wc -l < out/stubs.txt) functions of the others are stubs (out/stubs.txt);" \
	"asks the kernel for $(llvm-nm -u --format=just-symbols out/ath12k.o | grep -vc 'section\$') names"
