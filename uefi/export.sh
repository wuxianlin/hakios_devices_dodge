#!/bin/bash
# uefi/export.sh [TREE] -- the changes made to a tree of Mu-Silicium saved back into this directory, as uefi/apply.sh lays
# them on: the tree's commit as uefi/BASE; its changes to the files upstream has as uefi/patches/0001-mu-silicium.patch
# (binary files with them), and Mu_Basecore's as 0002-mu-basecore.patch; the port's own files (XnuLoader) as uefi/overlay/.
#   TREE   the tree with the changes (default: build/Mu-Silicium)
set -e
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
MU=${1:-$HERE/../build/Mu-Silicium}
git -C "$MU" rev-parse HEAD > "$HERE/BASE"
git -C "$MU" diff --binary --ignore-submodules=all > "$HERE/patches/0001-mu-silicium.patch"
git -C "$MU/Mu_Basecore" diff --binary > "$HERE/patches/0002-mu-basecore.patch"
git -C "$MU" ls-tree -r HEAD | awk '$2 == "commit" && $4 != "Binaries" { print $1, $2, $3 "\t" $4 }' > "$HERE/SUBMODULES"
rm -rf "$HERE/overlay"
for f in $(git -C "$MU" ls-files --others --exclude-standard | grep -v __pycache__); do
	mkdir -p "$HERE/overlay/$(dirname "$f")"
	cp "$MU/$f" "$HERE/overlay/$f"
done
echo "uefi/export.sh: base $(cut -c1-12 "$HERE/BASE"), $(wc -l < "$HERE/patches/0001-mu-silicium.patch") + $(wc -l < "$HERE/patches/0002-mu-basecore.patch") patch lines, $(find "$HERE/overlay" -type f | wc -l) files of its own"
