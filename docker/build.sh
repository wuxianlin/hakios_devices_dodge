#!/bin/bash
# docker/build.sh WHAT -- build inside the container (docker/run.sh makes it), in the environment of docker/env.sh.
#
#   docker/build.sh kernel       the kernel: build/hakios-xnu-kernel's kernel/build.sh (kernel/apply.sh makes the tree);
#                                the kernel comes out at build/xnu-12377-darwin/BUILD/obj/mach.development.bcm2837
#   docker/build.sh loader      the loader: arch/arm64/boot/build.sh, with the board's table (dodge among them)
#   docker/build.sh check       make check: the tree's own checks and host tests
#   docker/build.sh run CMD...  anything else, at /repo with the environment set
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd -P)
NAME="${HAKIOS_CTR:-hakios-dodge-build}"
[ "$(docker inspect -f '{{.State.Running}}' "$NAME" 2>/dev/null)" = true ] || "$REPO/docker/run.sh"
inside() { docker exec -u "$(id -u):$(id -g)" -e JOBS "$NAME" bash -c "source /repo/docker/env.sh; $*"; }
case "${1:-kernel}" in
kernel)
	inside '[ -f build/hakios-xnu-kernel/Makefile ] || kernel/apply.sh'
	# the tree's order (its Documentation/building.md): XNU assembled and patched, its dependencies, the kernel.  The radio's
	# driver (kernel/lx, Linux's ath12k) is not linked yet on this phone: docker/lx-until.sh fetches its sources and makes its
	# object, and the kernel is built again after it -- the Wi-Fi's own step, when it comes
	inside 'cd build/hakios-xnu-kernel && kernel/build.sh -j${JOBS:-$(nproc)}'
	K=build/xnu-12377-darwin/BUILD/obj/mach.development.bcm2837
	[ -s "$REPO/$K" ] && ls -la "$REPO/$K" && sha256sum "$REPO/$K" | cut -c1-16
	;;
loader)
	inside 'cd build/hakios-xnu-kernel && arch/arm64/boot/build.sh && ls -la arch/arm64/boot/loader.efi'
	;;
check)
	inside 'cd build/hakios-xnu-kernel && make check'
	;;
run)
	shift
	inside "$*"
	;;
*) echo "build.sh: no such command: $1 (kernel|loader|check|run CMD)" >&2; exit 2 ;;
esac
