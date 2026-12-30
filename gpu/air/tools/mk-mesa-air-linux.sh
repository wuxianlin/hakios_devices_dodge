#!/bin/bash
# K90's Mesa stack on Linux, for this kernel's Darwin 27 user space (the port on the common kernel's tree's build of it,
# under this branch's names): libdarwin-air.dylib -- the library
# K90's Metal driver compiles and draws with (tools/mesa/air/air_metal.h: the rwa_* contract) -- and its test
# program air_run.
#
# Sources, patch order and meson options are K90's tools/mk-mesa.sh at REBASE=26, and the options are those of the
# library on K90's phone (the same -D list, with the shader cache on). The toolchain is
# components/metal/tools/mk-mesa26-linux.sh's: LLVM's clang and ld64.lld (Ubuntu's clang-20, lld-20) with the
# iPhoneOS 16.5 SDK theos installs. Two things differ from K90's own build, as in that script, because ld64.lld is
# not Apple's ld64:
#   - the code is built for arm64 and the header then says arm64e. ld64.lld does not link arm64e with chained
#     fixups, and with classic binding opcodes dyld refuses the library in an arm64e process ("bad bind opcode
#     0x00"); chained fixups of the plain arm64 kind it takes. The code has no pointer authentication.
#   - the signature is ldid's (ad hoc), not codesign's.
#
# Patching is K90's: tools/mesa/*.patch with failures tolerated -- on 26.2.5 hunks of them are expected to fail
# or to be skipped (tools/mesa/rebase-26/README.md) -- then tools/mesa/rebase-26/*.patch strictly. What the
# first loop dropped is in out/patch.log, out/patch-rejects.txt and out/patch-survey.txt, and stops nothing, as
# at K90's. One patch of that layer is not K90's file as it is: rebase-26/0004-darwin-ctr-el0-sysctl.patch is the
# cache_ops_aarch64.c section of K90's 0004-turnip-msm-darwin.patch, which every Darwin build needs (CTR_EL0
# traps at EL0 under XNU, and libmesa_util is in this library); the Turnip sections of that patch are in
# tools/mesa/optional/, not applied. The build stops if cache_ops_aarch64.o reads CTR_EL0 after all.
#
# tools/mesa/port/*.patch, when there are any, are the port's own and come after rebase-26, strictly. Today one:
# air-run-guards.patch, without which air_run does not link (below).
#
# Needs: clang-20 and lld-20 (/usr/lib/llvm-20), bison, flex, ninja, python3; THEOS (default /theos) with
# sdks/iPhoneOS16.5.sdk and ldid. Meson (>= 1.4; K90 pins 1.12.1) and Mako: the system Python's when it has
# them, else a private venv that pip fills (the network).
#
#   MESA_TREE   the tree with tools/mesa and tools/mesa-stamp.sh (default: this script's .., components/metal/air)
#   OUT         where everything is written (default $MESA_TREE/build/mesa-air-linux)
#   AIR_RUN=1 (default) build the test program air_run too; a link failure of its own does not fail the build
#   TARBALL     mesa-$VERSION.tar.xz, to spare the download (default: $OUT's own, else Mesa's archive)
#   SHADER_CACHE=1 (default)
#               the ir3 disk cache (rebase-26/0015-ir3-disk-cache-darwin-uuid): /private/var/db/annibale-ir3cache,
#               mode 0777, has to be there at boot before a program that is not root loads the library
#               (a d line in etc/var.skel, darwin/userland/root26-darwin.sh). 0: no cache, nothing to make.
#   JOBS        ninja's -j (default: every processor)
#   INSTALL_DIR the directory the library says it is in (default /darwin/lib)
#
# Out, in $OUT/out: libdarwin-air.dylib, air_run, exports-rwa.txt (the rwa_* the library exports), built-from
# (what it was built from: patches, shim, AIR sources), patch.log, patch-rejects.txt, patch-survey.txt.
set -e
VERSION=26.2.5
SHA256=794b3d1729075dae7ebd47c7283b7ca0cdb5dec668f7f11cc0a5d82f6138a0a5
MESA_TREE=${MESA_TREE:-$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)}
OUT=${OUT:-$MESA_TREE/build/mesa-air-linux}
LLVM=${LLVM:-/usr/lib/llvm-20/bin}
THEOS=${THEOS:-/theos}
SDK=${SDK:-${DARWIN_SDK:-$THEOS/sdks/iPhoneOS16.5.sdk}}
INSTALL_DIR=${INSTALL_DIR:-/darwin/lib}
# (absolute: everything below runs in $OUT)
TARBALL=${TARBALL:+$(readlink -f "$TARBALL")}
LDID=${LDID:-$(command -v ldid || echo "$THEOS/toolchain/linux/iphone/bin/ldid")}
JOBS=${JOBS:-$(nproc)}
SHADER_CACHE=${SHADER_CACHE:-1}
for need in "$LLVM/clang" "$LLVM/ld64.lld" "$SDK/usr/lib/libSystem.tbd" "$MESA_TREE/tools/mesa/air/air_metal.h" \
		"$MESA_TREE/tools/mesa/darwin-drm/darwin_drm.c"; do
	[ -e "$need" ] || { echo "mk-mesa-air-linux.sh: $need is missing (LLVM=, THEOS=, SDK=, MESA_TREE=)"; exit 1; }
done
for tool in bison flex ninja python3; do
	command -v "$tool" > /dev/null || { echo "mk-mesa-air-linux.sh: $tool is missing"; exit 1; }
done
mkdir -p "$OUT/out"
cd "$OUT"

# --- the sources: the archive's with tools/mesa on top ------------------------------------------------------
# A tree patched with other patches than the current ones is of no use (K90's mk-mesa.sh): taken from the
# archive again whenever the hash of the patches moves. The shim and the AIR frontend are always the tree's
# current ones, copied in after the patching.
# (nullglob: tools/mesa/port/ -- the port's own patches, not K90's -- may be absent)
shopt -s nullglob
# (LC_ALL=C while the globs expand: the files go into the stamp in byte order, whatever the machine's locale)
lc_all=${LC_ALL-}; LC_ALL=C
BASE=("$MESA_TREE"/tools/mesa/*.patch)
REBASE=("$MESA_TREE"/tools/mesa/rebase-26/*.patch)
PORT=("$MESA_TREE"/tools/mesa/port/*.patch)
LC_ALL=$lc_all; unset lc_all
PATCH_FILES=("${BASE[@]}" "${REBASE[@]}" "${PORT[@]}")
PATCH_SUM=$(cat "${PATCH_FILES[@]}" | sha256sum | cut -d' ' -f1)
if [ ! -d mesa-$VERSION ] || [ "$(cat mesa-$VERSION/.darwin-patches 2> /dev/null)" != "$PATCH_SUM" ]; then
	if [ ! -f "${TARBALL:-$OUT/mesa-$VERSION.tar.xz}" ]; then
		curl -sL --fail -o mesa-$VERSION.tar.xz https://archive.mesa3d.org/mesa-$VERSION.tar.xz
	fi
	echo "$SHA256  ${TARBALL:-$OUT/mesa-$VERSION.tar.xz}" | sha256sum -c --quiet
	rm -rf mesa-$VERSION build
	tar xJf "${TARBALL:-mesa-$VERSION.tar.xz}"
	find mesa-$VERSION \( -name '*.rej' -o -name '*.orig' \) -delete
	# --batch, and the output kept: without it patch asks "File to patch:" and reads the closed stdin as
	# "skip the hunk", so a patch that no longer fits leaves neither a nonzero status nor a line anyone reads
	PATCHLOG=out/patch.log
	: > "$PATCHLOG"
	for p in "${BASE[@]}"; do
		patch -s --batch --no-backup-if-mismatch -d mesa-$VERSION -p1 < "$p" >> "$PATCHLOG" 2>&1 || true
	done
	for p in "${REBASE[@]}" "${PORT[@]}"; do
		patch -s --batch --no-backup-if-mismatch -d mesa-$VERSION -p1 < "$p" >> "$PATCHLOG" 2>&1 ||
			{ echo "mk-mesa-air-linux.sh: $p did not apply cleanly (out/patch.log)"; exit 1; }
	done
	REJECTS=$(find mesa-$VERSION -name '*.rej' | LC_ALL=C sort)
	DROPPED=$(grep -cE 'File to patch:|malformed patch' "$PATCHLOG" || true)
	# said once: 26.x is allowed to drop the old hunks, and the count is what tells a new drop from the known ones
	echo "mk-mesa-air-linux.sh: the base patches left $(printf '%s\n' "$REJECTS" | grep -c . || true) reject file(s), $DROPPED skip(s) (out/patch-rejects.txt, out/patch.log)"
	if [ -n "$REJECTS" ]; then printf '%s\n' "$REJECTS" > out/patch-rejects.txt; else : > out/patch-rejects.txt; fi
	{ echo "# mesa-$VERSION, patches $PATCH_SUM"
		find mesa-$VERSION \( -name '*.rej' -o -name '*.orig' \) -type f -print | LC_ALL=C sort
	} > out/patch-survey.txt
	echo "$PATCH_SUM" > mesa-$VERSION/.darwin-patches
fi
rm -rf mesa-$VERSION/src/darwin-drm mesa-$VERSION/src/compiler/air
cp -r "$MESA_TREE/tools/mesa/darwin-drm" mesa-$VERSION/src/darwin-drm
cp -r "$MESA_TREE/tools/mesa/air" mesa-$VERSION/src/compiler/air

# --- meson: the system's when it is new enough, else a private venv -------------------------------------------
if [ ! -x venv/bin/python3 ]; then
	SITE=
	# (sort -V: 1.12.1 is newer than 1.4, which a comparison of the strings does not know)
	if python3 -c 'import mako, mesonbuild' 2> /dev/null && [ "$(printf '%s\n1.4\n' "$(meson --version)" | sort -V | head -1)" = 1.4 ]; then
		SITE=--system-site-packages
	fi
	python3 -m venv $SITE venv
	[ -n "$SITE" ] || venv/bin/pip -q install "meson==1.12.1" mako pyyaml packaging
fi
export PATH=$OUT/venv/bin:$PATH
# Mesa's isaspec generator writes encode.h in set iteration order, which follows Python's per-process hash seed:
# without a fixed seed two builds of the same tree differ (K90's build-air.py)
export PYTHONHASHSEED=0

# The linker's flags go to the link only: on the compiler's line they fail every compile-only check meson makes
cat > cross.ini <<INI
[binaries]
c = ['$LLVM/clang', '-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK']
cpp = ['$LLVM/clang++', '-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK', '-stdlib=libc++']
objc = ['$LLVM/clang', '-target', 'arm64-apple-ios16.0', '-isysroot', '$SDK']
ar = '$LLVM/llvm-ar'
ranlib = '$LLVM/llvm-ranlib'
strip = '$LLVM/llvm-strip'
pkg-config = 'false'

[built-in options]
c_link_args = ['-fuse-ld=lld', '-Wl,-fixup_chains']
cpp_link_args = ['-fuse-ld=lld', '-Wl,-fixup_chains']
objc_link_args = ['-fuse-ld=lld', '-Wl,-fixup_chains']

[host_machine]
system = 'darwin'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'

[properties]
needs_exe_wrapper = true
INI
CACHE=disabled; [ "$SHADER_CACHE" = 1 ] && CACHE=enabled
# K90's list (tools/mk-mesa.sh, tools/k90auto/setup-mesa-arm64e.py): gallium softpipe + freedreno on the msm
# KMD through the shim, no Vulkan, EGL or GLX, OSMesa with GLES 2 and desktop GL (what rebase-26/0003 restores;
# only the two targets below are built, not libOSMesa)
MESON_ARGS="--wrap-mode=nofallback --prefix=$INSTALL_DIR --libdir=lib --buildtype=release -Db_ndebug=true
-Dplatforms= -Dgallium-drivers=softpipe,freedreno -Dfreedreno-kmds=msm -Dvulkan-drivers= -Dglx=disabled
-Degl=disabled -Dgbm=disabled -Dosmesa=true -Dllvm=disabled -Dshared-glapi=enabled -Dgles1=disabled
-Dgles2=enabled -Dopengl=true -Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dshader-cache=$CACHE
-Dvalgrind=disabled -Dlibunwind=disabled -Dglvnd=disabled -Dvideo-codecs= -Dtools= -Dgallium-va=disabled
-Dlmsensors=disabled -Dbuild-tests=false"
# shellcheck disable=SC2086  # (MESON_ARGS is a list of words)
if [ ! -f build/build.ninja ] || [ "$(cat build/.meson-args 2> /dev/null)" != "$MESON_ARGS" ]; then
	rm -rf build
	meson setup build mesa-$VERSION --cross-file cross.ini $MESON_ARGS > meson-setup.log ||
		{ tail -20 meson-setup.log >&2; echo "mk-mesa-air-linux.sh: meson setup failed (meson-setup.log)"; exit 1; }
	echo "$MESON_ARGS" > build/.meson-args
fi
LIB=src/gallium/drivers/freedreno/libdarwin-air.dylib
ninja -C build -j"$JOBS" "$LIB" > ninja.log ||
	{ grep -A20 FAILED ninja.log | head -40; echo "mk-mesa-air-linux.sh: the build failed (ninja.log)"; exit 1; }

# air_run, the test program, after the library and on its own: with K90's rebase-26/0012 and without the port's
# tools/mesa/port/air-run-guards.patch it does not link (eleven rwa_* guards that air_metal.c alone defines), and
# that is no reason to drop the library
AIR_RUN=${AIR_RUN:-1}
rm -f out/air_run
AIR_RUN_OUT=
if [ "$AIR_RUN" = 1 ]; then
	if ninja -C build -j"$JOBS" src/gallium/drivers/freedreno/air_run > ninja-air_run.log; then
		AIR_RUN_OUT=out/air_run
	else
		grep -A3 'undefined symbol' ninja-air_run.log | head -40
		echo "mk-mesa-air-linux.sh: air_run did not build (ninja-air_run.log); the library is not affected"
	fi
fi

# CTR_EL0 traps at EL0 under XNU (rebase-26/0004-darwin-ctr-el0-sysctl.patch): the one object file that would
# read it must not, whatever became of the patches. By the instruction's encoding -- mrs xN, ctr_el0 is 0xd53b0020
# with the register in its low five bits -- because the name ctr_el0 is in the object either way, as a symbol's.
python3 - $(find build -name 'cache_ops_aarch64.c.o') <<'PY'
import struct, sys
def reads_ctr_el0(data):
    words = struct.unpack('<%dI' % (len(data) // 4), data[:len(data) // 4 * 4])
    return sum((word & 0xffffffe0) == 0xd53b0020 for word in words)
# the test itself is tested: the instruction with either register, and tpidr_el0's, which is not it
assert reads_ctr_el0(struct.pack('<I', 0xd53b0020)) == 1 and reads_ctr_el0(struct.pack('<I', 0xd53b0021)) == 1
assert reads_ctr_el0(struct.pack('<I', 0xd53bd040)) == 0
bad = [path for path in sys.argv[1:] if reads_ctr_el0(open(path, 'rb').read())]
if not sys.argv[1:] or bad:
    raise SystemExit('mk-mesa-air-linux.sh: %s: cache_ops_aarch64.o reads CTR_EL0, or was not built: '
                     'rebase-26/0004-darwin-ctr-el0-sysctl.patch is not in this build' % (', '.join(bad) or 'no object'))
PY

# --- out: stripped, named as on the device, arm64e in the header, signed ---------------------------------------
"$LLVM/llvm-strip" -x -o out/libdarwin-air.dylib "build/$LIB"
"$LLVM/llvm-install-name-tool" -id "$INSTALL_DIR/libdarwin-air.dylib" out/libdarwin-air.dylib
# (air_run, when it built: the install name it would link the library by, as on the device)
[ -z "$AIR_RUN_OUT" ] || cp build/src/gallium/drivers/freedreno/air_run "$AIR_RUN_OUT"
[ -z "$AIR_RUN_OUT" ] || "$LLVM/llvm-install-name-tool" -change /darwin/lib/libdarwin-air.dylib "$INSTALL_DIR/libdarwin-air.dylib" "$AIR_RUN_OUT" 2> /dev/null || true
# arm64e in the header (CPU_SUBTYPE_ARM64E with the pointer-authentication ABI bit), then signed: the signature
# covers the header
python3 - out/libdarwin-air.dylib $AIR_RUN_OUT <<'PY'
import struct, sys
for path in sys.argv[1:]:
    with open(path, 'r+b') as f:
        magic, cputype = struct.unpack('<II', f.read(8))
        assert magic == 0xfeedfacf and cputype == 0x0100000c, path
        f.write(struct.pack('<I', 0x80000002))
PY
"$LDID" -S out/libdarwin-air.dylib $AIR_RUN_OUT
# the install name as dyld will read it, checked here rather than on the phone (K90's mk-mesa.sh)
ID=$("$LLVM/llvm-objdump" --macho --private-headers out/libdarwin-air.dylib | awk '/LC_ID_DYLIB/{id=1} id && $1=="name"{print $2; exit}')
[ "$ID" = "$INSTALL_DIR/libdarwin-air.dylib" ] || { echo "mk-mesa-air-linux.sh: the library carries the install name '$ID', not $INSTALL_DIR/libdarwin-air.dylib"; exit 1; }
# the interface the driver calls, kept as a manifest beside the library: a library that exports no rwa_* at all
# is a build that stopped including the sources (K90's mk-mesa.sh)
"$LLVM/llvm-nm" -gU out/libdarwin-air.dylib | awk '{ print $NF }' | LC_ALL=C sort > out/exports-rwa.txt
RWA=$(grep -c '^_rwa_' out/exports-rwa.txt || true)
[ "$RWA" -gt 0 ] || { echo "mk-mesa-air-linux.sh: the library exports no rwa_* at all: the interface of tools/mesa/air/air_metal.h is not in it"; exit 1; }
grep -qx _rwa_compute_get_reflection out/exports-rwa.txt || { echo "mk-mesa-air-linux.sh: _rwa_compute_get_reflection is not exported (K90's build-air.py looks for it)"; exit 1; }
# what this was built from, written last, as the stamp that says a successful build happened (K90's mesa-stamp.sh)
{ cat "${PATCH_FILES[@]}" "$MESA_TREE"/tools/mesa/darwin-drm/* "$MESA_TREE"/tools/mesa/air/*
  echo "mesa-$VERSION SHADER_CACHE=$SHADER_CACHE AIR_RUN=$AIR_RUN port-patches=${#PORT[@]} $MESON_ARGS"; } | sha256sum > out/built-from
echo "mk-mesa-air-linux.sh: Mesa $VERSION: $OUT/out/libdarwin-air.dylib ($(stat -c %s out/libdarwin-air.dylib) bytes, $RWA rwa_* functions, shader cache $CACHE," \
	"air_run $( [ -n "$AIR_RUN_OUT" ] && echo built || echo NOT\ built )${PORT:+, tools/mesa/port: ${#PORT[@]} patch(es)}"
