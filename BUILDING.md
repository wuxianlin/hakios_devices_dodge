# Building

On Linux (or WSL 2), with Docker; about 10 GB of disk for the kernel's tree and its dependencies, 5 GB more for the
UEFI's, and 35 GB more for iOS's images (an IPSW of Apple's unpacked, and what is made of it: section 7). Nothing here
writes to the phone -- that is `./bench`'s alone, and it writes nothing either: everything runs from RAM.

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

The steps below in their order: the kernel, the loader, the UEFI, the UEFI's three files where `./bench` looks for them,
and -- where an IPSW of Apple's is there (`build/ipsw/`, or `HAKIOS_IOS=`) -- the images of iOS (section 7).
The CI ([.github/workflows/build.yml](.github/workflows/build.yml)) runs the same steps on a bare runner, with theos made
as above. The kernel takes five minutes from nothing where Apple's release is at hand (its dependencies, cached by a build
before, are not fetched again); the UEFI's tree, with its submodules, is 3 GB from GitHub and its build some minutes more.

## 3. The kernel

```sh
kernel/apply.sh                 # upstream hakios-xnu-kernel at kernel/BASE into build/hakios-xnu-kernel: the patches, the overlay, the board
docker/build.sh kernel          # kernel/build.sh there, in the container: XNU assembled and patched, its dependencies, the kernel
```

The kernel comes out at `build/xnu-12377-darwin/BUILD/obj/mach.development.bcm2837`.  Built in that order: the kernel, the radio's
driver (`tools/mk-wifi-driver.sh`: Linux's ath12k of `wifi/ath12k/src`, unmodified, with the pieces of the kernel's layer for
Linux drivers that are ath12k's (`wifi/ath12k/lx12`) over the tree's `kernel/lx`, compiled in the container as FreeBSD kernel code
for an Apple arm64 kernel and tied into one object, `$XNUDEPS/build/ath12k/out/ath12k.o` -- it needs the linker the kernel's build
makes, and FreeBSD's sources, fetched once and kept), and the kernel again, which links the object when it is there: the log says
"with the Wi-Fi driver".  `docker/build.sh radio` makes the object alone.  `kernel/BASE` is the upstream commit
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

## 7. iOS 27.2: the images of Darwin, and its start

What a boot of iOS is made of is in the kernel repository's own tools (`darwin/tools/`, `darwin/userland/`; its
`Documentation/darwin26-boot.md` has the order and what each step is for).  `tools/ios-build.sh` runs them in the
container (`docker/build.sh image`), in the order of its steps `unpack loader libraries metal fw small system`:

```sh
HAKIOS_IOS=DIR docker/run.sh     # the container with an IPSW unpacked elsewhere on this machine mounted as build/ios27 (DIR:
                                 # what darwin/tools/unpack.sh leaves); or the IPSW itself under build/ipsw/, which `unpack` takes
docker/build.sh image            # every step; `docker/build.sh image small system`: some of them (the small image's step
                                 # wants what the metal step left in IOS/obj once: the Metal plug-in and its library)
```

The small image carries the phone's firmware as `/fw` (`docker/build.sh image fw small` once the firmware is there: `fw-bt/`,
`fw-wifi/peach_v2/` and `fw-gpu/` by default, `FW=` names the directories; what an earlier run left there is gone first) -- the Bluetooth
driver reads its controller's patch and configuration from it, and the radio's bring-up its firmware, board data, regulatory
database and microcodes --, and, where this clone has `fw-wifi/network` (never committed: `.gitignore`), the network's name and
passphrase as `/fw/network`, which the radio joins as the kernel starts.  It also carries configd's preference by which iOS gives the
Wi-Fi's `en0` a network service, which the small image's template of `/private/var` puts in before configd starts (without it the
network is joined and no address ever comes).

The audio DSP's image is too much for the small image (41 MB: the loader takes 63 MB of a run's payload, kernel and small image
together, `max-download-size`), so it is the SYSTEM image's `/fw` (`docker/build.sh image system`: `mkimage26.py`'s `AUDIO_FW=`,
which `tools/ios-build.sh` sets to `fw-audio/` -- `adsp.mdt` and its parts, `adsp_dtb.mdt` and its, `amdb_reg.bin`, the DSP's module
registration, and `aw882xx_acf.bin`, the amplifiers' configuration), where `drivers/soc/adsp.c` and the sound read them once the root
is mounted, which `adsp=1` waits for.  The small image's firmware is read from the image as it lies in memory, uncompressed, which is
why it is not squeezed in instead.

Under `IOS` (`build/ios27`; some 35 GB of an unpacked IPSW and what is made of it): `dyld-strip/`, the dyld shared cache
through `pacstrip` -- arm64e code made runnable on cores without pointer authentication --, with corecrypto's FIPS value put
right (`darwin/tools/fips26.py`: the iPhone's pair of 27.2, read off this phone's first boot); `obj/`, the libraries the
kernel inserts into a few of Darwin's processes (`darwin/userland/inj26.sh`); `root26-darwin.apfs`, the small image,
`/darwin` of the boot: init, stage0, those libraries (`darwin/userland/root26-darwin.sh`); `jobs26`, the launchd jobs; and
`system.apfs`, the root file system: the files of the IPSW as `darwin/tools/mkimage26.py --prune` keeps them, with
`RAM_APPS=0` (the user apps that merely take space left out too: one download carries 4 GiB - 1) and `METAL=1` (the Metal libraries
that what draws with the Adreno 830 asks for: 4290 MB, 5 MB under the limit -- `METAL=0` leaves them out again).

The `metal` step is what draws with the Adreno 830 (the kernel side is the eleventh and the twelfth patches of `kernel/series`:
the GPU's driver, and the GPU's service as K90's driver asks of it): K90's Metal driver over the AIR library (`gpu/`).  It fetches Mesa 26.2.5 from archive.mesa3d.org, patches it and cross-builds it on Linux (LLVM's clang and
`ld64.lld` of `/usr/lib/llvm-20`, the iPhoneOS 16.5 SDK of theos, a private venv's meson: all in the container) into
`libdarwin-air.dylib`, three minutes on every processor; a patch set that changed rebuilds it, and what it makes is under
`gpu/air/build/`, never committed.  Then the plug-in (`gpu/metal.sh`), and both land in `IOS/obj/` as the other libraries do, for the
small image's step, which puts them in as `/darwin/lib/DarwinMetal.bundle` and `/darwin/lib/libdarwin-air.dylib` with the two
cache directories of theirs in the template of `/private/var` (`METAL_PLUGIN=air`: `tools/ios-build.sh` sets it for this board).
The system image has linked `/System/Library/Extensions/DarwinMetal.bundle` to `/darwin/lib/DarwinMetal.bundle` since it was
first made, so it is not made again for the plug-in; it is made again for the Metal libraries (`docker/build.sh image system`,
five minutes).

The loader is built here once more with the identity of the IPSW's own device tree (`IOS/DeviceTree.bin`: an iPhone12,1,
for 27.2's 24B119), which Darwin 27.2 needs ([the kernel repository's `images.md`](https://github.com/oosexgang/hakios-xnu-kernel/blob/darwin/Documentation/images.md),
"Which iPhone Darwin is told it is").  That identity is Apple's data: a loader built with it stays on this machine (the
CI's is built without one, and publishes nothing of this step).

On the phone, from `build/hakios-xnu-kernel` -- everything from RAM, as before:

```sh
IOS=../ios27 ./bench ramdisk      # the system image into the phone's memory, once: 4.2 GB, two minutes; it stays across runs
IOS=../ios27 BENCH_SECS=900 ./bench run    # iOS 27.2: a plain run, the board's own arguments (boot { } of board.dts) -- the kernel
                                           # on the last prime core with the loader keeping its own, the other six cores, the
                                           # touch screen watched, the brightness the kernel's --, fifteen minutes of it
./bench screenshot                # the panel as it is now: during a run too (the loader answers the host while the kernel
                                  # is on another core)
./bench reboot                    # back in Android
```

The kernel's message buffer is a ring -- of about two minutes with the defconfig's `systrace=1`, of three or four with
`systrace=0`; it is the volume of the other lines that decides -- and the display driver's first lines (its panel scan among them)
are said at the kernel's own start, half a minute before the first frame: the log of a run that reaches the lock screen has lost
them, unless `keep_words=panel,refresh` is among the boot arguments (`BENCH_CMDLINE`: every line with one of the words is kept apart
from the ring, and is in the log's "kept lines" part).  `display_probe=1` (a look at the panel's timing and the display controller's
pipes for a person) stops this phone's boot thread on the way: not for a run that is to come up.

A defconfig's arguments replace the board's of the same name (`BENCH_DEFCONFIG=NAME`): `phone_first` is one core and every
part off, what the first boots were made with; `BENCH_CMDLINE="cpus=8 touchscreen=-1"` then names what a run is to have
(`touchscreen=-1`: the controller brought up and its reports logged, nothing posted to Darwin -- the bring-up look).

`./bench run` sends the small image with the kernel (`BENCH_RAMDISK`, `$IOS/root26-darwin.apfs`) and the identity
(`firmware/dodge/identity.bin`: the device tree).  `./bench fresh` restarts the loader after a run (one kernel a session) and
means to send the resident image again from its record; where it says it did not, `./bench ramdisk` again before `./bench run`
-- a kernel without the image has no root, and panics at `/sbin/launchd`.  With the kernel on the loader's own core
(`cpus=8` without `bootcpu=`: the first boots' way) the loader cannot answer during the run, and `./bench screenshot` says so;
`rec_secs=N rec_start=S` in the boot arguments then keeps N seconds of the screen, S seconds after the first frame, and
`./bench recording OUT.mp4 --frames DIR` brings them back (a third of the panel's resolution; `--frames` wants no ffmpeg).
Sessions of that kind longer than about five minutes have reset the phone (README, Boot).

What the log says when all is well, in its order: `board: dodge (OnePlus 13, sm8750): display-scan touch-synaptics`,
`backlight: dcs: DSI controller at 0xae94000: version 2.9 (0x20090000), ctrl 0x1f5 (on, command)`, `backlight: dcs: the panel's
brightness is ours: 1 to 4094, 2 bytes MSB first, command mode`, `buttons: step 5: watching power volume-up volume-down, every
16 ms: power is the side button`, `synaptics: regulator ldob4 at 0x40800: 1800 mV`, `synaptics: identify: TouchComm version byte 0x1, mode 1 (application), part "S3910PA0B0-15.2."`,
`synaptics: touchscreen ready, 14399x31679, ten contacts; polling IRQ gpio162 at 125 Hz`, `=== init: process 1, started as
/darwin/sbin/init ===`, `=== 35 checks, 0 failed ===`, `$ exec /sbin/launchd.darwin`, `Darwin Bootstrapper Version 7.0.0` (iOS 27.2's launchd), the boot tasks,
`Returned from calling the FIPS_POST function in the corecrypto.dylib: result = true`, `(boot) <Notice>: Early boot complete.
Continuing system boot.`, `exec: SpringBoard gets DYLD_INSERT_LIBRARIES=...`, `exec: backboardd gets ...`, `darwin-brightness: backboardd: BrightnessSystemClient:
setProperty:forKey: ours`, `MiniIOMobileFramebuffer: opened by backboardd`, `MiniIOMobileFramebuffer: panel scan: a refresh every 16556 us,
read out in 6864 us`, then its frames: `fps: ... 60.0 a second while moving` -- the lock screen,
drawn on the processor (no GPU driver on this branch yet); and Bluetooth, whose driver says `bt-uart: the sleep clock's pin made an
output as Android has it ... MODE_CTL 0x1`, `nothing from the controller at its first power-up; it is started again (1 of 2)`,
`retry 1: BT_EN low for 150 ms, the supplies left on`, `answered`, `product id 0x210c19 ... ROM version 0x6d58`,
`/fw/hmtbtfw20.tlv taken`, `/fw/hmtnv20.bin taken`, `identification complete; the firmware taken`, and the user space's `darwin:
BlueTool: "boot": the kernel's controller is Darwin's: done (kern.darwin.bt_state 2)`, `bt: com.apple.uart.sk.bluetooth connected
by bluetoothd` (the driver's lines are in the log's "kept lines" part: `keep_words=bt-uart,bt:` in `BENCH_CMDLINE` has them
all); and Wi-Fi, `pcie: 7: THE LINK IS UP (the link training's state 17)`, `pcie: 11: mhi: the boot is over: the firmware runs
(EE 2, state 0x2)`, `pcie: 14: wlfw: THE FIRMWARE IS READY`, `ath12k: Wi-Fi 7 Hardware name: Peach v2 PCIe 17cb:110e`, `lx: the radio
is the link behind en0`, `lx: THE NETWORK IS JOINED: frames can pass`, `wifi: THE NETWORK OF THE FILE IS JOINED`, `net_test: en0:
inet 192.168.1.107 netmask 255.255.255.0` (`keep_words=pcie,lx:,wifi,ath12k,sta:,net:`); and audio, `adsp: TRUSTZONE HAS
AUTHENTICATED THE IMAGE AND LET THE AUDIO DSP OUT OF RESET`, `adsp: THE AUDIO DSP SAYS IT IS UP`, `adsp: 11: THE AUDIO SERVICES ARE UP`,
`adsp: THE AUDIO DSP IS UP AND LINKED, its audio services up (AudioReach, over GPR)`, `sound: THE AUDIOREACH PLAYBACK RUNS`, `sound: Darwin
plays: the amplifiers are started`, `speaker: THE AMPLIFIER 0x35, slot 1 RUNS`, `sound: the feeder stops` (`keep_words=adsp,sound,speaker`); and the motor, `haptic: the driver and boost converter are configured`,
`haptic: THE MOTOR PLAYS WHAT IOS PLAYS`, `haptic: tap 1:` (`keep_words=haptic`); and the GPU, `adreno8: 3: THE CX HALF IS UP`,
`adreno8: 11: GMU firmware started`, `adreno8: 12: THE GMU'S MESSAGE QUEUES ARE UP`, `adreno8: 13: THE FIRMWARE HAS ITS ORDERS`, `adreno8: 22: completed`,
`adreno8: DarwinGPU registered with A830 BOs and standard HWSCHED submission` (`keep_words=adreno8`), and what draws with it --
`DarwinGPU client opened`, `render pipelines: 1 built`, `targetDeviceArchitecture answers` (`keep_words=DarwinGPU,annibalemetal`:
K90's driver prints a heartbeat a second for each program that draws, so the ring is the last seconds of the run); with
`adsp=1` the DSP's steps go to the kernel's own log alone and the loader's has the few lines that say how it went -- `adsp_loud=1` has the
steps in the loader's too, as the runs that brought it up had).  `launchd_unsecure_cache=1` (in `boot { }` of `board.dts`) is
what lets launchd take the jobs of the system image without Apple's signature and AMFI: without it its boot task
`launchd_cache_loader` aborts ("Unable to find AMFI") and launchd panics.
