# build.sh -- what a boot is made of so far, from this repository, on this machine: the kernel, the loader, the UEFI.
# The same steps, in the same order, as the CI runs them (.github/workflows/build.yml); each runs in the build container,
# which docker/run.sh makes the first time (BUILDING.md: theos beside it).
#
#   1. the kernel   docker/build.sh kernel (kernel/apply.sh makes the tree of hakios-xnu-kernel under build/)
#   2. the loader   docker/build.sh loader
#   3. the UEFI     uefi/apply.sh, uefi/build.sh: the firmware's three files under build/uefi/
#   4. the firmware where the tree's tools look for it: build/hakios-xnu-kernel/firmware/dodge/uefi/ (./bench, mkboot.py)
#   5. iOS          docker/build.sh image: the images of Darwin 27.2 of an IPSW of Apple's (tools/ios-build.sh) -- when there
#                   is one: build/ipsw/*.ipsw, or an unpacked one (HAKIOS_IOS=DIR docker/run.sh mounts it as build/ios27);
#                   without one the step says so and is left out
#
#   HAKIOS_MU=DIR     a checkout of Mu-Silicium to clone from instead of GitHub (uefi/apply.sh)
#   HAKIOS_IOS=DIR    an IPSW unpacked elsewhere on this machine (darwin/tools/unpack.sh), for step 5
set -e
REPO=$(cd "$(dirname "$(readlink -f "$0")")" && pwd -P)
cd "$REPO"
echo "== 1. the kernel"
docker/build.sh kernel
echo "== 2. the loader"
docker/build.sh loader
echo "== 3. the UEFI"
bash uefi/apply.sh && bash uefi/build.sh
echo "== 4. the firmware for ./bench"
mkdir -p build/hakios-xnu-kernel/firmware/dodge/uefi
cp build/uefi/SILICIUM_UEFI.fd build/uefi/BootShim.bin build/uefi/device-tree.dtb build/hakios-xnu-kernel/firmware/dodge/uefi/
echo "== 5. iOS: the images of Darwin"
if ls build/ipsw/*.ipsw > /dev/null 2>&1 || [ -f "${HAKIOS_IOS:-build/ios27}/DeviceTree.bin" ]; then
	docker/build.sh image
else
	echo "   (no IPSW: build/ipsw/ has none, and ${HAKIOS_IOS:-build/ios27} is not an unpacked one: BUILDING.md, section 7)"
fi
echo "== done: the kernel at build/xnu-12377-darwin/BUILD/obj/mach.development.bcm2837, the loader at build/hakios-xnu-kernel/arch/arm64/boot/loader.efi"
echo "   on the phone (BUILDING.md, section 6): cd build/hakios-xnu-kernel && ./bench enter"
