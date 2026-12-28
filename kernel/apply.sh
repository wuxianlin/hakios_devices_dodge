#!/bin/bash
# kernel/apply.sh [CHECKOUT] -- the tree of hakios-xnu-kernel as the OnePlus 13's port has it on its darwin branch.
#
# The upstream repository's branch darwin at the commit kernel/BASE; the patches of kernel/series applied in their order
# (each one a feature of the port, and each only what had to change in the repository's own files); the port's own files
# laid over the tree as they are, from kernel/overlay/ (upstream has no device-level drivers: what is new is a file over
# the tree, not a patch); and this repository's device package (board.dts and soc.dtsi) as arch/arm64/boot/dts/dodge/ of
# the tree, where the kernel's build reads a board.
#
#   CHECKOUT   where the tree is or is to be made: an existing checkout of the repository (it is brought to BASE first),
#              else a clone is made there, of the one commit, without the history.  Default: build/hakios-xnu-kernel
#              beside this repository's root.
#
#   HAKIOS_UPSTREAM   the repository's address (default: oosexgang/hakios-xnu-kernel on GitHub)
#
# Nothing of upstream is kept in this repository but these patches: this script makes the tree anew each time it is run
# elsewhere.  A tree the series was applied to already (the series' digest is written into .dodge-series) is left as it is;
# one of another series is made anew, as a tree from nothing would be.
# Then, in the build environment (BUILDING.md): kernel/build.sh there makes the kernel.
set -e
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
CHECKOUT=${1:-$ROOT/build/hakios-xnu-kernel}
URL=${HAKIOS_UPSTREAM:-https://github.com/oosexgang/hakios-xnu-kernel.git}
BASE=$(cat "$HERE/BASE")
DIGEST=$( { cat "$HERE/BASE" "$HERE/series" "$HERE"/patches/*.patch; find "$HERE/overlay" -type f 2>/dev/null | LC_ALL=C sort | xargs -r cat; } | sha256sum | cut -c1-16)

mkdir -p "$(dirname "$CHECKOUT")"
if [ -e "$CHECKOUT/.git" ]; then          # (a directory, or the file of a work tree: a checkout either way)
	# the base fetched for the tree to be sure of it; a tree that has it already is not stopped by a network that is not there
	git -C "$CHECKOUT" fetch -q origin "$BASE" 2>/dev/null || git -C "$CHECKOUT" cat-file -e "$BASE^{commit}" 2>/dev/null ||
		git -C "$CHECKOUT" fetch -q origin darwin
	git -C "$CHECKOUT" checkout -q "$BASE"
else
	rm -rf "$CHECKOUT"
	git init -q "$CHECKOUT"
	git -C "$CHECKOUT" remote add origin "$URL"
	git -C "$CHECKOUT" fetch -q --depth 1 origin "$BASE"
	git -C "$CHECKOUT" checkout -q FETCH_HEAD
fi
if [ -f "$CHECKOUT/.dodge-series" ] && [ "$(cat "$CHECKOUT/.dodge-series")" = "$DIGEST" ]; then
	echo "== $CHECKOUT has the series ($DIGEST) already"
else
	# (a tree an earlier series was applied to is put back first: upstream's files as they are at BASE, the files the overlay laid
	# the time before gone -- .dodge-overlay is their list --, so that what is made here is what a fresh clone would have)
	git -C "$CHECKOUT" reset -q --hard "$BASE"
	if [ -f "$CHECKOUT/.dodge-overlay" ]; then
		(cd "$CHECKOUT" && xargs -d '\n' rm -f -- < .dodge-overlay)
	fi
	echo "== the series on $(git -C "$CHECKOUT" rev-parse --short HEAD):"
	while read -r patch; do
		printf '   %s\n' "$patch"
		git -C "$CHECKOUT" apply --whitespace=nowarn "$HERE/patches/$patch"
	done < <(grep -v '^#' "$HERE/series")
	if [ -d "$HERE/overlay" ]; then
		cp -a "$HERE/overlay/." "$CHECKOUT/"
		(cd "$HERE/overlay" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) > "$CHECKOUT/.dodge-overlay"
	fi
	printf '%s\n' "$DIGEST" > "$CHECKOUT/.dodge-series"
fi
echo "== the device package as arch/arm64/boot/dts/dodge/"
mkdir -p "$CHECKOUT/arch/arm64/boot/dts/dodge"
cp "$ROOT/board.dts" "$ROOT/soc.dtsi" "$CHECKOUT/arch/arm64/boot/dts/dodge/"
echo "== done: $CHECKOUT"
echo "   next: the build environment (BUILDING.md), and kernel/build.sh there"
