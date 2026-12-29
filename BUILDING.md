# Building

On Linux (or WSL 2), with Docker; about 10 GB of disk for the kernel's tree and its dependencies, and 5 GB more for the
UEFI's. Nothing here writes to the phone -- that is `./bench`'s alone, and it writes nothing either: everything runs from RAM.

## 1. The build environment

```sh
docker/run.sh          # builds the image hakios-build:hakios-dodge once (docker/Dockerfile), starts the container hakios-dodge-build
```

The image is self-contained; beside it the build needs **theos** -- cctools' `ld64`, `ldid` and the iPhoneOS 16.5 SDK -- on
the host, where `docker/run.sh` mounts it (`~/theos`, or `THEOS_DIR=`):

```sh
git clone -q https://github.com/theos/theos.git ~/theos
mkdir -p ~/theos/toolchain/linux/iphone
curl -fsSL https://github.com/L1ghtmann/llvm-project/releases/latest/download/iOSToolchain-x86_64.tar.xz \
  | tar -xJ -C ~/theos/toolchain/linux/iphone --strip-components=2
git clone -q --depth 1 --filter=blob:none --sparse https://github.com/theos/sdks.git /tmp/sdks
git -C /tmp/sdks sparse-checkout set iPhoneOS16.5.sdk
mkdir -p ~/theos/sdks && mv /tmp/sdks/iPhoneOS16.5.sdk ~/theos/sdks/
```

`HAKIOS_REBUILD=1 docker/run.sh` makes the image again from the Dockerfile as it is now and the container anew, after the
Dockerfile changed.  `docker/run.sh shell` is a shell in the container, at `/repo`, with the environment of `docker/env.sh`.

Where the network is slow, both trees can come from a checkout already on the machine: `HAKIOS_UPSTREAM=DIR kernel/apply.sh`
(a clone of hakios-xnu-kernel that has the commit of `kernel/BASE`: it is cloned from there, not from GitHub) and
`HAKIOS_MU=DIR ./build.sh` (the same for the tree of Mu-Silicium; its submodules, and those Mu_Basecore lists, are still
fetched from GitHub, by the build too -- on a slow line that is the long step: an hour here). Apple's XNU release, which the kernel's build fetches and assembles
into `build/xnu-12377-darwin` beside the tree, is taken from a git repository too when one is given:
`kernel/assemble.sh --from DIR ../xnu-12377-darwin` in the tree, once, before the first `kernel/build.sh`.

## 2. Everything, in one go

```sh
./build.sh
```

The steps below in their order: the kernel, the loader, the UEFI, and the UEFI's three files where `./bench` looks for them.
The CI ([.github/workflows/build.yml](.github/workflows/build.yml)) runs the same steps on a bare runner, with theos made
as above. The kernel takes five minutes from nothing where Apple's release is at hand (its dependencies, cached by a build
before, are not fetched again); the UEFI's tree, with its submodules, is 3 GB from GitHub and its build some minutes more.

## 3. The kernel

```sh
kernel/apply.sh                 # upstream hakios-xnu-kernel at kernel/BASE into build/hakios-xnu-kernel: the patches, the overlay, the board
docker/build.sh kernel          # kernel/build.sh there, in the container: XNU assembled and patched, its dependencies, the kernel
```

The kernel comes out at `build/xnu-12377-darwin/BUILD/obj/mach.development.bcm2837`.  `kernel/BASE` is the upstream commit
the patches were made on; when the patches are made anew on a newer one, it is changed with them.  The tree is made with
this repository's `board.dts` and `soc.dtsi` as `arch/arm64/boot/dts/dodge/`, where the kernel's build reads a board; its
own checks of them are `tools/boards.py check` and `tools/boards.py doctor dodge` in the tree, and `make check` runs
everything that needs no phone (`docker/build.sh check`).

To change a file of the tree: work in `build/hakios-xnu-kernel`, then `git -C build/hakios-xnu-kernel diff > …` is the
patch of one feature more in `kernel/patches/`, named in `kernel/series`; a file of the phone's own goes to `kernel/overlay/`
at its path. `kernel/apply.sh` makes the tree anew from these each time they change.

## 4. The loader

```sh
docker/build.sh loader          # arch/arm64/boot/loader.efi, with the board's table (dodge among them)
```

It is linked for the payload address of this phone's UEFI memory map, `0xF0000000` (`docker/env.sh`: `PAYLOAD_BASE`), where
the firmware's boot shim copies what follows it in the boot image.

The loader carries the identity Darwin is told it is, made from the device tree of an unpacked IPSW beside the tree
(`../ios27/DeviceTree.bin`: `build/ios27/` here). Without one it is built with a placeholder identity and says so: enough
for the kernel's first boots, not for Darwin's own user space, which the images of a boot bring with them.

## 5. The UEFI

```sh
uefi/apply.sh                   # Mu-Silicium at uefi/BASE into build/Mu-Silicium, its submodules at their commits: the overlay, the two patches
uefi/build.sh                   # the firmware in the container: build/uefi/{SILICIUM_UEFI.fd, BootShim.bin, device-tree.dtb}
```

`HAKIOS_MU=DIR` names a checkout of Mu-Silicium to clone from instead of GitHub; `HAKIOS_MU_NOSUBMODULES=1` (the CI's check)
makes the tree without them, the patches alone.  `uefi/build.sh TREE` builds a tree elsewhere than under `build/`.
`uefi/export.sh` saves the changes of a tree back into `uefi/`.

The firmware is built by the clang-20 the kernel is built by, in the container.  The three files are the phone's own (the
vendor's drivers are in the firmware, and its device tree): they are never committed (`build/` is ignored), and `./build.sh`
copies them to `build/hakios-xnu-kernel/firmware/dodge/uefi/`, where `./bench` and `mkboot.py` pack the boot image with them.

## 6. On the phone

In `build/hakios-xnu-kernel/` (the kernel repository's own tool, `./bench`; the phone connected, in Android with USB
debugging or in its bootloader):

```sh
./bench state                    # where the phone is
./bench enter                    # the loader started with fastboot boot: the UEFI, then the loader on USB
./bench log                      # what the loader said: display W x H at ADDRESS, platform dodge
BENCH_DEFCONFIG=phone_first BENCH_RAMDISK=none BENCH_SECS=45 ./bench run    # the kernel, every core boot { } gives it (eight), nothing of the phone on
BENCH_CMDLINE=cpus=1 BENCH_DEFCONFIG=phone_first BENCH_RAMDISK=none ./bench run    # the same on one core
./bench screenshot               # the panel as the kernel left it
./bench reboot                   # back in Android
```

`./bench` starts nothing on a phone whose `fastboot getvar product` is not `sun` (`boot { }` of `board.dts`).  A kernel has
run in a session of the loader: `./bench fresh` starts the loader anew before the next (`scripts/phone-day.sh` does it
before each run but the first).  The boot image is made for the header version 4 that this phone's bootloader takes
(`uefi { }` of `board.dts`, `header-version`; the patch of `kernel/series`).

What the first run's log says when all is well, in its order: `Darwin Kernel Version 12377.121.6`; `gic: v3, distributor …`;
the loader's `cores for the kernel, in the order it takes them: 0 100 200 300 400 500 10000 10100` (the two prime cores
last: a second cluster, `core-mpidrs` of `soc.dtsi`); `GenericARMPE: all 8 processors are running`; `MiniIOMobileFramebuffer: display … on a panel of 1440x3168`; then, with no
system image sent, `Waiting on … IOMedia … Apple_HFS` until the run's time is up, and `kernel: started; no panic; back in the
loader` from `./bench`. The kernel's drivers say what they find on the screen (the console), which `./bench screenshot` shows.
