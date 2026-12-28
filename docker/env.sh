# The environment every build of this port runs under (sourced; nothing here is run on its own): the kit of the U880's port.
#
# clang-20's tools first on PATH; the theos toolchain (cctools' ld64, ldid, libtool) LAST, so that the system's cc and ld
# are what "cc" and "ld" name (gcc links its host tools with GNU ld: cctools' ld, first on the path, refused its "--64")
# -- the Darwin libraries name theos' ld64 themselves (DARWIN_LD); THEOS, where the kernel's compiler looks for the SDK;
# LC_ALL=C (the kernel's tools read make's English messages).
#
# LOADER_CFLAGS: where the loader looks for its payload.  0xF0000000 is the reservation of this phone's UEFI memory map
# (64 MB), to which the firmware's boot shim copies what follows it -- the loader of a "fastboot boot" image is made with it
# (uefi/ of this repository; it is the tree's own default, arch/arm64/boot/src/conventions.h).
: "${PAYLOAD_BASE:=0xF0000000}"
: "${PAYLOAD_MAX_SIZE:=0x04000000}"
export LC_ALL=C
export PATH="/usr/lib/llvm-20/bin:/usr/local/bin:/usr/bin:/bin:/theos/toolchain/linux/iphone/bin:$PATH"
export THEOS=${THEOS:-/theos}
export XNU_CLANG_DIR=/usr/lib/llvm-20/bin
export LOADER_CFLAGS="-DPAYLOAD_BASE=${PAYLOAD_BASE}ULL -DPAYLOAD_MAX_SIZE=${PAYLOAD_MAX_SIZE}ULL"
