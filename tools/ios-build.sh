#!/bin/bash
# tools/ios-build.sh [STEP...] -- what a boot of iOS on the OnePlus 13 is made of, from this repository and an IPSW of Apple's
# (27.2 here; 26.6.2 is built the same way: the tree's tools are named for 26 and take 27 as they take it): run in the build
# container (docker/build.sh image), the kernel built (docker/build.sh kernel) and the firmware of the UEFI built
# (uefi/build.sh).  The steps are the common repository's own, in the order of its Documentation/darwin26-boot.md; what is
# the phone's is its device package (board.dts: the board of the kernel, the loader and the small image) and its firmware
# (fw-*/, into the small image's /fw when a driver asks for it).
#
#   IPSW=FILE      the IPSW, to unpack (default: the one file under build/ipsw/).  Without one, IOS is to be an unpacked
#                  IPSW already: what darwin/tools/unpack.sh leaves, made here before or mounted into the container
#                  (HAKIOS_IOS=DIR docker/run.sh mounts it as build/ios27)
#   IOS=DIR        where it is unpacked and what is made of it (default: build/iosNN, NN the IPSW's major version -- build/ios27
#                  for 27.2 --: the tree's mkjobs.py reads the Darwin version from the name of that directory)
#   FW="fw-bt ..."     the fw-*/ directories whose files go into the small image's /fw (default fw-bt fw-wifi/peach_v2 fw-gpu:
#                  Bluetooth's, the WCN7850's and the Adreno 830's); the audio DSP's image is the system image's /fw (the system step)
#   IMAGE=ram|flash   the system image: ram (the default) is the chosen files of the IPSW, what ./bench sends into the phone's
#                  memory once and the kernel mounts as its root file system (/dev/md0: mkimage26.py --prune, 4.2 GB);
#                  flash is the system volume as it is, for a phone that keeps it on its own storage (mkimage26.py
#                  --whole --flash), with darwin-write.py to put it there
#   METAL=0         leaves the Metal libraries out of the system image again (they are in by default: what draws the screen
#                  with the Adreno 830 asks for them; mkimage26.py's METAL=1)
#   JOBS=N          the Metal library's build: ninja's -j (default: every processor of the container's)
#   FIPS_STORED=HEX FIPS_COMPUTED=HEX
#                  corecrypto's FIPS self test over the cache as pacstrip rewrote it (darwin/tools/fips26.py): the iPhone's
#                  cache of 27.2 (24B119, the files here) is the default, read off this phone's first boot; the tool's own
#                  pair is the iPhone's of 26.6.2.  Another cache gives its two values from the log of a first boot ("In
#                  variable" is STORED, "MAC generated" is COMPUTED)
#
#   tools/ios-build.sh --dir        prints IOS and exits: package.sh and the CI name the system image by it
#
#   unpack         darwin/tools/unpack.sh when there is an IPSW and IOS is not unpacked yet; then the cache through
#                  pacstrip (IOS/dyld-strip: arm64e code made runnable on cores without pointer authentication), and
#                  fips26.py (corecrypto's self-test value)
#   loader         the loader, with the identity of that device tree (arch/arm64/boot/build.sh; the iPhone's own, so
#                  that Darwin 27.2 takes the phone for the device whose files the image holds)
#   libraries      darwin/userland/inj26.sh: the libraries the kernel inserts into processes
#   fw             the phone's firmware as the small image's /fw: the files of the fw-*/ directories whose drivers are on
#                  (FW; default fw-bt), laid flat into firmware/dodge/fw/, which root26-darwin.sh copies into /fw
#   metal           what draws with the Adreno 830: K90's Metal driver over the AIR library (gpu/), into IOS/obj as the
#                  other libraries are -- libdarwin-air.dylib, Mesa 26.2.5 with K90's patches of it built by LLVM's clang and
#                  ld64.lld against the iPhoneOS 16.5 SDK (gpu/air/tools/mk-mesa-air-linux.sh; gpu/air/build, never
#                  committed; the tarball from archive.mesa3d.org when it is not there), and DarwinMetal, the plug-in
#                  (gpu/metal.sh), with its plist
#   small          darwin/userland/root26-darwin.sh: IOS/root26-darwin.apfs (/darwin), with jobs26 for the system image;
#                  METAL_PLUGIN=air: K90's driver is the Metal plug-in of this board (the Arcturus Engine drives the A6xx)
#   system         darwin/tools/mkimage26.py: IOS/system.apfs, the root file system of the boot, with the Metal libraries
#                  (METAL=1; the image is to stay under 4 GiB - 1)
#
#   tools/ios-build.sh                 every step: unpack loader libraries metal fw small system
set -eo pipefail
REPO=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd -P)
BOARD=dodge
TREE=$REPO/build/hakios-xnu-kernel
[ -f "$TREE/Makefile" ] || { echo "ios-build.sh: no tree at $TREE (kernel/apply.sh makes it)" >&2; exit 1; }
IPSW=${IPSW:-$(ls "$REPO"/build/ipsw/*.ipsw 2>/dev/null | head -1 || true)}
[ -z "${IPSW:-}" ] || case $IPSW in /*) ;; *) IPSW=$REPO/$IPSW ;; esac
if [ -z "${IOS:-}" ]; then
	if [ -n "${IPSW:-}" ]; then
		MAJOR=$(unzip -p "$IPSW" BuildManifest.plist |
			python3 -c 'import plistlib, sys; print(plistlib.loads(sys.stdin.buffer.read())["ProductVersion"].split(".")[0])')
		IOS=$REPO/build/ios$MAJOR
	else
		# (no IPSW: the unpacked one under build/, named by its version, or mounted there as build/ios27)
		found=$(ls -d "$REPO"/build/ios[0-9][0-9] 2>/dev/null || true)
		[ "$(echo "$found" | grep -c .)" = 1 ] ||
			{ echo "ios-build.sh: no IPSW under build/ipsw/ and not exactly one unpacked under build/ ($(echo $found | tr '\n' ' ')): IPSW=FILE or IOS=DIR says which" >&2; exit 1; }
		IOS=$found
	fi
fi
export IOS HAKIOS_BOARD=$BOARD
[ "${1:-}" != --dir ] || { echo "$IOS"; exit 0; }
for step in ${*:-unpack loader libraries fw small system}; do
	case $step in
	unpack)
		if [ -f "${IPSW:-}" ] && { [ ! -d "$IOS/rootfs/System" ] || [ ! -d "$IOS/cryptex/os" ]; }; then
			echo "== unpack: $(basename "$IPSW")"
			(cd "$TREE" && darwin/tools/unpack.sh "$IPSW" "$IOS")
		fi
		[ -d "$IOS/rootfs/System" ] && [ -f "$IOS/DeviceTree.bin" ] ||
			{ echo "ios-build.sh: $IOS is not an unpacked IPSW (no rootfs/System, or no DeviceTree.bin)" >&2; exit 1; }
		# shellcheck source=../build/hakios-xnu-kernel/darwin/userland/env.sh
		source "$TREE/darwin/userland/env.sh"          # (the cross compiler, the SDK, pacstrip: made if it is not there)
		if [ ! -s "$IOS/dyld-strip/dyld_shared_cache_arm64e" ]; then
			echo "== pacstrip: the dyld shared cache ($(date '+%T'))"
			mkdir -p "$IOS/dyld-strip"               # (pacstrip copies the cache's files there itself, into a directory that is)
			"$PACSTRIP" cache "$IOS/dyld-strip" "$IOS"/dyld/dyld_shared_cache_arm64e{,.[0-9]*}
			echo "== pacstrip: done ($(date '+%T'))"
		fi
		# (the boot task "fips" checks an HMAC over corecrypto's code, which pacstrip changed: the stored value is put right.  The
		# tool knows the iPhone's cache of 26.6.2; the iPhone's of 27.2 is here, read off this phone's first boot of 27.2
		# (2026-12-29: "In variable" is STORED, "MAC generated" is COMPUTED) -- the pair renoir's notes have; FIPS_STORED and
		# FIPS_COMPUTED name another cache's)
		[ -s "$IOS/model" ] || python3 - "$IOS/BuildManifest.plist" > "$IOS/model" <<'PY'
import plistlib, sys
m = plistlib.load(open(sys.argv[1], 'rb'))
c = m['BuildIdentities'][0]['Info']['DeviceClass']        # the board: n104ap for an iPhone12,1
print(m['ProductBuildVersion'] + ' ' + c + ' ' + c.rstrip('ap').upper())
PY
		echo "   $(cat "$IOS/model")"
		case $(cut -d' ' -f1 "$IOS/model") in
		24B119) : "${FIPS_STORED:=AE2C707EB9149A03BA76C9B332CA5C2FBF758191271C221E28EACA40D8065C18}"
			: "${FIPS_COMPUTED:=F0BBB5196E13FC74FEF80014965B915B0882AD557535BCAA07E34BA4959771D1}" ;;
		esac
		if [ -n "${FIPS_STORED:-}" ] && [ -n "${FIPS_COMPUTED:-}" ]; then
			python3 "$TREE/darwin/tools/fips26.py" "$IOS/dyld-strip" "$FIPS_STORED" "$FIPS_COMPUTED"
		else
			python3 "$TREE/darwin/tools/fips26.py" "$IOS/dyld-strip"      # (the tool's own pair: the iPhone's cache of 26.6.2)
		fi
		;;
	loader)
		echo "== loader (with the identity of $IOS/DeviceTree.bin)"
		(cd "$TREE" && IOS="$IOS" arch/arm64/boot/build.sh) && ls -la "$TREE/arch/arm64/boot/loader.efi"
		;;
	libraries)
		echo "== libraries"
		(cd "$TREE" && IOS="$IOS" bash darwin/userland/inj26.sh)
		;;
	metal)
		# K90's Metal driver over the AIR library (gpu/metal.sh, gpu/air/tools/mk-mesa-air-linux.sh): what draws with the
		# Adreno 830, for boot-arg metal=1 and METAL_PLUGIN=air (the small image).  The library first: Mesa, patched and
		# cross-built on Linux (the tarball fetched when gpu/air/build has not got it; a patch set that changed rebuilds
		# it), then the plug-in, which is compiled against the driver's own AIR sources' contract (air/tools/mesa/air/
		# air_metal.h) -- the two must be a pair.  Both land in IOS/obj as the other libraries do (darwin/userland/env.sh's
		# OBJ), and the small image's step takes them from there with all the *.dylib.  Run through docker/build.sh, whose
		# environment (docker/env.sh: LC_ALL, the LLVM of /usr/lib/llvm-20 on the PATH, THEOS) the library's build takes.
		echo "== metal: the AIR library ($(date '+%T'))"
		(cd "$REPO" && JOBS="${JOBS:-$(nproc)}" gpu/air/tools/mk-mesa-air-linux.sh)
		cp "$REPO/gpu/air/build/mesa-air-linux/out/libdarwin-air.dylib" "$IOS/obj/"
		cp "$REPO/gpu/air/build/mesa-air-linux/out/air_run" "$IOS/obj/" 2> /dev/null || true
		echo "== metal: the plug-in"
		(cd "$REPO" && TREE="$TREE" bash gpu/metal.sh)
		;;
	fw)
		# the phone's firmware as the small image's /fw, where the drivers of this branch look for it: every file of the fw-*/
		# directories whose drivers are on (FW, space separated), laid flat -- darwin/userland/root26-darwin.sh copies
		# firmware/BOARD/fw/ of the tree into the image.  fw-bt: the Bluetooth controller's (bluetooth { } of board.dts
		# names the files); fw-wifi/peach_v2: the WCN7850's, the second revision's (wifi { }: its image booted over MHI, its
		# board data, its regulatory database, its microcodes); the others when their drivers come.  The audio DSP's image
		# fw-gpu: the Adreno 830's (adreno { } of the SoC file: its GMU's firmware gen80000_gmu.bin, the 3D core's SQE and AQE
		# microcodes, the zap shader gen80000_zap.mbn).  The audio DSP's image (fw-audio, 45 MB) is not here: the loader takes
		# 63 MB of a run's payload, kernel and small image together, so it is
		# the system image's /fw (the system step: AUDIO_FW), where drivers/soc/adsp.c reads it once the root is mounted
		for dir in ${FW:-fw-bt fw-wifi/peach_v2 fw-gpu}; do
			[ -d "$REPO/$dir" ] || { echo "ios-build.sh: no $REPO/$dir" >&2; exit 1; }
		done
		# (what an earlier run left there is gone first: the list is the directory's whole content)
		rm -rf "$TREE/firmware/$BOARD/fw"
		mkdir -p "$TREE/firmware/$BOARD/fw"
		for dir in ${FW:-fw-bt fw-wifi/peach_v2 fw-gpu}; do
			cp "$REPO/$dir"/* "$TREE/firmware/$BOARD/fw/"
		done
		# the network the radio joins as the kernel starts (wifi { }, drivers/net/wifi.c: the name and the passphrase): this
		# clone's fw-wifi/network, never committed (.gitignore), never printed; root26-darwin.sh makes it /fw/network
		if [ -f "$REPO/fw-wifi/network" ]; then
			install -m 0600 "$REPO/fw-wifi/network" "$TREE/firmware/$BOARD/fw/network"
		fi
		echo "== the phone's firmware for the small image: $(find "$TREE/firmware/$BOARD/fw" -type f | wc -l) files, from ${FW:-fw-bt fw-wifi/peach_v2 fw-gpu}$([ -f "$TREE/firmware/$BOARD/fw/network" ] && echo ', and the network')"
		;;
	small)
		# (METAL_PLUGIN=air: this board's GPU is the Adreno 830, which K90's Metal driver over the AIR library draws with;
		# this tree's Arcturus Engine drives the A6xx family.  The plug-in, its plist and the library are IOS/obj's, from
		# the metal step.)
		echo "== the small image"
		(cd "$TREE" && IOS="$IOS" METAL_PLUGIN=air bash darwin/userland/root26-darwin.sh)
		;;
	system)
		echo "== the system image ($(date '+%T'))"
		case ${IMAGE:-ram} in
		ram)
			# (the chosen files of the IPSW, for a phone that loads the image into its memory: ./bench ramdisk -- one
			# fastboot download, so under 4 GiB - 1: RAM_APPS=0 leaves out the user apps that merely take space, as well)
			# (AUDIO_FW: the audio DSP's image as /fw of the image -- mkimage26.py, where the modem's is put the same way)
			# (METAL=1: the Metal libraries that what draws with the Adreno 830 asks for -- MPSImage's, RenderBox's, CoreImage's
			# ci_stdlib and the small ones: without them their frameworks assert or crash, as with the A6xx's engine)
			(cd "$TREE" && IOS="$IOS" RAM_APPS=0 LAUNCHDAEMONS="$IOS/jobs26" WORK="$IOS/image-tree-prune" AUDIO_FW="$REPO/fw-audio" \
				METAL=${METAL:-1} python3 darwin/tools/mkimage26.py --prune "$IOS/system.apfs") ;;
		flash)
			# (the system volume as it is -- every language, font, sound and application -- for the phone's own storage:
			# about twice the pruned one's; darwin-write.py puts it there)
			(cd "$TREE" && IOS="$IOS" LAUNCHDAEMONS="$IOS/jobs26" WORK="$IOS/image-tree" AUDIO_FW="$REPO/fw-audio" \
				METAL=${METAL:-1} python3 darwin/tools/mkimage26.py --whole --flash "$IOS/system.apfs") ;;
		*) echo "ios-build.sh: IMAGE is ram or flash" >&2; exit 2 ;;
		esac
		echo "== the system image: done ($(date '+%T'))"; ls -la "$IOS/system.apfs"
		;;
	*) echo "ios-build.sh: no such step: $step (unpack | loader | libraries | metal | fw | small | system)" >&2; exit 2 ;;
	esac
done
