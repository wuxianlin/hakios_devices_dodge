#!/bin/bash
# docker/run.sh [THEOS-DIR] -- make the build container if it is not there, then leave it running.
#
#   docker/run.sh shell          a shell in it, the environment set (docker/env.sh), at /repo
#   HAKIOS_REBUILD=1 docker/run.sh
#                                the image made again from docker/Dockerfile as it is now (what did not change is cached) and the
#                                container anew: after the Dockerfile changed
#   HAKIOS_NO_THEOS=1 docker/run.sh
#                                the container without theos: for the UEFI alone (uefi/build.sh), which needs none of it
#   HAKIOS_IOS=DIR docker/run.sh
#                                an IPSW unpacked elsewhere on this machine (darwin/tools/unpack.sh's directory), mounted at
#                                build/ios27: what the images of Darwin are made of (tools/ios-build.sh), without a copy
#
# The container (hakios-dodge-build, of the image hakios-build:hakios-dodge) mounts this repository at /repo -- its build/ is
# where the kernel's tree, the UEFI's tree and what the builds make go -- and theos (cctools' ld64 and the iPhoneOS 16.5 SDK)
# at /theos.
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd -P)
NAME="${HAKIOS_CTR:-hakios-dodge-build}"
IMAGE="${HAKIOS_IMAGE:-hakios-build:hakios-dodge}"
REBUILD=${HAKIOS_REBUILD:-}
THEOS_DIR="${1:-${THEOS_DIR:-$HOME/theos}}"
IOS_DIR=${HAKIOS_IOS:-}
[ -z "$IOS_DIR" ] || [ -f "$IOS_DIR/DeviceTree.bin" ] || {
	echo "run.sh: $IOS_DIR is not an unpacked IPSW (no DeviceTree.bin in it: darwin/tools/unpack.sh makes one)" >&2
	exit 1
}
[ -z "$IOS_DIR" ] || IOS_DIR=$(readlink -f "$IOS_DIR")

MOUNTS=(-v "$THEOS_DIR":/theos)
if [ -z "${HAKIOS_NO_THEOS:-}" ]; then
	[ -x "$THEOS_DIR/toolchain/linux/iphone/bin/ld" ] || {
		echo "run.sh: $THEOS_DIR is not theos with its Linux toolchain (BUILDING.md says how it is made)" >&2
		exit 1
	}
	[ -d "$THEOS_DIR/sdks/iPhoneOS16.5.sdk" ] || {
		echo "run.sh: no iPhoneOS16.5.sdk under $THEOS_DIR/sdks (BUILDING.md)" >&2
		exit 1
	}
else
	MOUNTS=()
fi
if [ "${1:-}" = shell ]; then
	docker exec -it -u "$(id -u):$(id -g)" "$NAME" bash -lc "source /repo/docker/env.sh; cd /repo; bash"
	exit
fi
if [ -n "$REBUILD" ]; then
	docker rm -f "$NAME" >/dev/null 2>&1 || true
	docker build -t "$IMAGE" --build-arg UID="$(id -u)" --build-arg GID="$(id -g)" "$REPO/docker"
fi
docker inspect "$NAME" >/dev/null 2>&1 || {
	docker image inspect "$IMAGE" >/dev/null 2>&1 || {
		echo "== building $IMAGE (once)"
		docker build -t "$IMAGE" --build-arg UID="$(id -u)" --build-arg GID="$(id -g)" "$REPO/docker"
	}
	docker run -d --name "$NAME" -v "$REPO":/repo ${MOUNTS[@]+"${MOUNTS[@]}"} \
		${IOS_DIR:+-v "$IOS_DIR":/repo/build/ios27} "$IMAGE" >/dev/null
	echo "== the container $NAME started"
}
[ "$(docker inspect -f '{{.State.Running}}' "$NAME")" = true ] || docker start "$NAME" >/dev/null
