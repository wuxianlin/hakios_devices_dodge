#!/bin/bash
# uefi/apply.sh [CHECKOUT] -- Mu-Silicium as the OnePlus 13's port has it, made anew from this repository.
#
#   CHECKOUT   where Mu-Silicium is or is to be cloned (default: build/Mu-Silicium): the upstream at uefi/BASE, of the one
#              commit, with the submodules the build needs at the commits of uefi/SUBMODULES (not Binaries: the dodge
#              platform takes none of its drivers), then, in this order:
#     uefi/overlay/                        the port's own files over the tree: XnuLoader, the stage that starts the loader
#     uefi/patches/0001-mu-silicium.patch   what the port needed of Mu-Silicium's own files (the shim's copy of the payload,
#                                          the memory map, Sec, the boot manager, the logos)
#     uefi/patches/0002-mu-basecore.patch   the same in Mu_Basecore
#
#   HAKIOS_MU   the upstream's address (default: Project-Silicium/Mu-Silicium); a checkout of it on this machine serves too
#   HAKIOS_MU_NOSUBMODULES=1   the submodules are not fetched and 0002 not applied (a check of the patches alone)
#
# Nothing of upstream is kept in this repository but these patches: this script makes the tree anew each time it is run
# elsewhere.  A tree the series was applied to already (its digest is written into .dodge-series) is left as it is.
# Then uefi/build.sh builds the firmware in the container.
set -eo pipefail
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
CHECKOUT=${1:-$ROOT/build/Mu-Silicium}
URL=${HAKIOS_MU:-https://github.com/Project-Silicium/Mu-Silicium.git}
BASE=$(cat "$HERE/BASE")
DIGEST=$( { cat "$HERE/BASE" "$HERE/SUBMODULES" "$HERE"/patches/*.patch; find "$HERE/overlay" -type f | LC_ALL=C sort | xargs cat; } | sha256sum | cut -c1-16)

mkdir -p "$(dirname "$CHECKOUT")"
if [ -e "$CHECKOUT/.git" ]; then
	git -C "$CHECKOUT" fetch -q origin "$BASE" 2>/dev/null || git -C "$CHECKOUT" fetch -q origin main
	git -C "$CHECKOUT" checkout -q "$BASE"
else
	rm -rf "$CHECKOUT"
	git init -q "$CHECKOUT"
	git -C "$CHECKOUT" remote add origin "$URL"
	git -C "$CHECKOUT" fetch -q --depth 1 origin "$BASE"
	git -C "$CHECKOUT" checkout -q FETCH_HEAD
fi
ready=0
if [ -f "$CHECKOUT/.dodge-series" ] && [ "$(cat "$CHECKOUT/.dodge-series")" = "$DIGEST" ]; then
	ready=1
	if [ -z "${HAKIOS_MU_NOSUBMODULES:-}" ]; then
		while read -r mode type commit path; do
			[ "$mode" = 160000 ] && [ ! -e "$CHECKOUT/$path/.git" ] && ready=0       # (a clone that failed the time before)
		done < "$HERE/SUBMODULES"
	fi
fi
if [ "$ready" = 1 ]; then
	echo "== $CHECKOUT has the port already ($DIGEST)"
	exit 0
fi
echo "== the submodules the build needs, at BASE's commits (not Binaries: this platform takes none of its drivers)"
while read -r mode type commit path; do
	[ "$mode" = "160000" ] || continue
	[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || { [ -e "$CHECKOUT/$path/.git" ] || rm -rf "$CHECKOUT/$path"; }
	[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || git -C "$CHECKOUT" submodule update --init --quiet -- "$path" 2>&1 | tail -2
done < "$HERE/SUBMODULES"
# (not --recursive: what the build reads is taken one by one -- Mu_Basecore's four --; the rest of what they list is for tests
# and for SPDM, and among them openssl's whole history, a gigabyte)
for path in BaseTools/Source/C/BrotliCompress/brotli MdeModulePkg/Library/BrotliCustomDecompressLib/brotli \
	MdePkg/Library/BaseFdtLib/libfdt MdeModulePkg/Universal/RegularExpressionDxe/oniguruma; do
	[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || git -C "$CHECKOUT/Mu_Basecore" submodule update --init --quiet -- "$path" 2>&1 | tail -2
done
if [ -z "${HAKIOS_MU_NOSUBMODULES:-}" ]; then
	while read -r mode type commit path; do
		[ "$mode" = 160000 ] || continue
		[ "$(git -C "$CHECKOUT/$path" rev-parse HEAD)" = "$commit" ] || {
			echo "uefi/apply.sh: $path is not at the commit of uefi/SUBMODULES" >&2; exit 1; }
	done < "$HERE/SUBMODULES"
fi
echo "== the overlay, the patches"
# (a tree of another series is put back first: upstream's files as they are at BASE, here and in Mu_Basecore, and the files the
# overlay laid the time before gone -- .dodge-overlay is their list --, so that what is made here is what a clone from nothing has)
git -C "$CHECKOUT" reset -q --hard "$BASE"
# (Mu_Basecore only where it is a checkout of its own: without the submodules the path is an empty directory, and git asked
# there would find the repository above it)
[ ! -e "$CHECKOUT/Mu_Basecore/.git" ] || git -C "$CHECKOUT/Mu_Basecore" reset -q --hard
if [ -f "$CHECKOUT/.dodge-overlay" ]; then
	(cd "$CHECKOUT" && xargs -d '\n' rm -f -- < .dodge-overlay)
fi
cp -a "$HERE/overlay/." "$CHECKOUT/"
(cd "$HERE/overlay" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) > "$CHECKOUT/.dodge-overlay"
printf '   %s\n' 0001-mu-silicium.patch
git -C "$CHECKOUT" apply --whitespace=nowarn "$HERE/patches/0001-mu-silicium.patch"
[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || { printf '   %s\n' 0002-mu-basecore.patch; git -C "$CHECKOUT/Mu_Basecore" apply --whitespace=nowarn "$HERE/patches/0002-mu-basecore.patch"; }
printf '%s\n' "$DIGEST" > "$CHECKOUT/.dodge-series"
echo "== done: $CHECKOUT"
echo "   next: uefi/build.sh"
