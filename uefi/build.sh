#!/bin/bash
# uefi/build.sh [TREE] -- the phone's UEFI in the build container (docker/run.sh makes it), after uefi/apply.sh: the three
# files a boot image is made of go to build/uefi/: SILICIUM_UEFI.fd, BootShim.bin (built once more with PAYLOAD_BASE: the
# shim that copies the payload on, 0xF0000000 here), device-tree.dtb.  Mu-Silicium's own build (build_uefi.py, RELEASE,
# CLANGPDB).
#   TREE   the tree of Mu-Silicium with the port applied (default: build/Mu-Silicium), mounted into the container at /repo/build
set -e
REPO=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd -P)
NAME="${HAKIOS_CTR:-hakios-dodge-build}"
TREE=${1:-$REPO/build/Mu-Silicium}
[ -d "$TREE/.git" ] || { echo "uefi/build.sh: no tree at $TREE: uefi/apply.sh first" >&2; exit 1; }
[ -f "$TREE/Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/XnuLoader.c" ] || bash "$REPO/uefi/apply.sh" "$TREE"
[ "$(docker inspect -f '{{.State.Running}}' "$NAME" 2>/dev/null)" = true ] || "$REPO/docker/run.sh"
# (the tree is the repository's own build directory, which the container has at /repo: elsewhere it is mounted for this run)
#
# In the container, nasm: stuart would fetch mu_nasm as a NuGet package, which wants Mono; the container's own nasm stands in
# for it.  The directory is the dependency's (its name and _extdep), the files in the host's (Linux-x86-64: os, arch, bit),
# which the "set_path" flag puts on the path; the state file, with the version of the descriptor (BaseTools/Bin/
# nasm_ext_dep.yaml), stuart looks for in the dependency's directory itself (external_dependency.py: contents_dir) -- and
# is written into the host's too.
case "$TREE" in
"$REPO"/build/*) IN=/repo/build/${TREE#"$REPO"/build/}; DOCKER=(docker exec -u "$(id -u):$(id -g)" "$NAME") ;;
*) IN=/uefi-tree; DOCKER=(docker run --rm -u "$(id -u):$(id -g)" -v "$REPO:/repo" -v "$TREE:/uefi-tree" hakios-build:hakios-dodge) ;;
esac
mkdir -p "$REPO/build/uefi"            # (where the container keeps the log of stuart: build/uefi/stuart.log)
"${DOCKER[@]}" bash -c '
	source /repo/docker/env.sh
	cd '"$IN"' || exit 1
	[ -f Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/XnuLoader.c ] || { echo "uefi/build.sh: the tree has not the port" >&2; exit 1; }
	# The tools of Mu as build_uefi.py fetches them (the external dependencies of stuart: BaseTools built, the binaries of the
	# crypto library): it does so on a tree without a Build/ directory, so the first time there is none
	[ -d venv ] || { rm -rf Build; python3 -m venv venv && venv/bin/pip -q install -r /repo/uefi/pip-requirements.txt; }
	# nasm of the container where stuart looks for the one it would fetch (mu_nasm, a NuGet package that wants Mono): the
	# state file in the directory of the dependency (its name and _extdep: where external_dependency.py looks for it,
	# contents_dir) and in the directory of the host (Linux-x86-64: os, arch, bit -- where the files are, which the
	# "set_path" flag puts on the path), each with the version of the descriptor (BaseTools/Bin/nasm_ext_dep.yaml)
	N=Mu_Basecore/BaseTools/Bin/mu_nasm_extdep
	V=$(python3 -c "import json, sys; s = open(sys.argv[1]).read(); print(json.loads(s[s.index(\"{\"):])[\"version\"])" Mu_Basecore/BaseTools/Bin/nasm_ext_dep.yaml)
	mkdir -p "$N/Linux-x86-64" && echo "version: $V" > "$N/extdep_state.yaml" && echo "version: $V" > "$N/Linux-x86-64/extdep_state.yaml"
	ln -sf /usr/bin/nasm "$N/Linux-x86-64/nasm"; ln -sf /usr/bin/ndisasm "$N/Linux-x86-64/ndisasm"
	export CLANGPDB_AARCH64_PREFIX=aarch64-linux-gnu- GCC_AARCH64_PREFIX=aarch64-linux-gnu-
	venv/bin/python build_uefi.py -d dodge -r RELEASE > /repo/build/uefi/stuart.log 2>&1 || { tail -30 /repo/build/uefi/stuart.log; exit 1; }
	grep -q "PROGRESS - Success" /repo/build/uefi/stuart.log || { tail -8 /repo/build/uefi/stuart.log; exit 1; }
	make -B -C BootShim REQUIRES_KERNEL_HEADER=1 FD_BASE=0xa7100000 FD_SIZE=0x300000 CFLAGS="--target=aarch64-linux-gnu -DPAYLOAD_BASE=0xF0000000ULL" > /dev/null
	ls -la Build/dodgePkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd BootShim/BootShim.bin'
cp "$TREE/Build/dodgePkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd" "$TREE/BootShim/BootShim.bin" "$TREE/Resources/DTBs/dodge.dtb" "$REPO/build/uefi/"
mv "$REPO/build/uefi/dodge.dtb" "$REPO/build/uefi/device-tree.dtb"
ls -la "$REPO/build/uefi/" | awk 'NR > 3 && $9 != "stuart.log" { print "   " $5, $9 }'
