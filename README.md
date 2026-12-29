# hakios_devices_dodge -- HakiOS for the OnePlus 13, on the kernel's darwin branch

A [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel) device repository: everything the OnePlus 13 (dodge: Qualcomm
SM8750 "sun", Snapdragon 8 Elite; Adreno 830) needs to boot on the kernel repository's `darwin` branch (Apple's XNU
12377.121.6, Darwin 26 and 27) -- with nothing flashed: `fastboot boot` starts the phone's firmware, the loader and the
kernel from RAM, and a reboot brings Android back.

This is the `darwin` branch. `main` is the port on the kernel repository's earlier line (hakios 2.3.4: XNU 8796, iOS 16.5),
which boots to iOS's home screen with Wi-Fi, Bluetooth in part, the GPU through Mesa and a data volume kept in Android's
`/data`; it is not built from here. The port of this phone's drivers to the `darwin` branch is made here, one feature a
commit.

Nothing of the upstream repository and nothing of [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) is kept
here: the port is **patches and an overlay** against pinned revisions of both (`kernel/BASE`, `uefi/BASE`) -- what had to
change in theirs is a patch, what is the port's own is a file --, split by what a change is, so that a newer upstream can be
taken by making the patches anew.

## What is here

| Where | What |
| --- | --- |
| `board.dts`, `soc.dtsi` | The device package: what the phone has and where, in the form the kernel repository's tools read (`arch/arm64/boot/dts/_template/` of a checkout says every key). Made by `tools/boards.py new` from the phone's own device tree (2026-12-29), with what no device tree has taken from the port on `main`: the display's clock offsets, the I/O window, the framebuffer's address, the UEFI's |
| `kernel/` | HakiOS's kernel repository as the phone needs it: `BASE` (its branch `darwin`, pinned); `series` and `patches/` -- four patches: the boot image's header version 4, which this phone's bootloader takes and upstream's `mkboot.py` did not make; each core's MPIDR by number, for the two prime cores (a second cluster that `core-shift` alone cannot name), in the loader, its tools and the board's text; and the S3910 touch controller in `touch-synaptics`: its power wiring, its protocol's version 1 framing, its answer in the ok status, and what `touch { }` and the checker say of it; and the display clock controller's registers mapped whole (the SM8750's power switch and clocks lie past the 0x4000 bytes the display scan and the brightness driver mapped of it); `overlay/` -- the port's own files over the tree, empty so far |
| `uefi/` | Mu-Silicium for the phone at its pinned revision: the port's own files (`overlay/`: XnuLoader, the stage that starts the loader), the patches by what they change, and `apply.sh`, `build.sh`, `export.sh`. Upstream carries the dodge platform package itself |
| `docker/` | The build container and `docker/build.sh`, the entry to every build step (the kit of the U880's port, [hakios-u880](https://github.com/wuxianlin/hakios-u880)) |
| `build.sh` | Everything in one go here, as the CI does it: the kernel, the loader, the UEFI, and iOS's images where an IPSW is there |
| `tools/ios-build.sh` | The images of iOS 27.2 of an IPSW of Apple's, by the kernel repository's own tools (`docker/build.sh image`): the dyld cache made runnable on these cores, the libraries the kernel inserts into Darwin's processes, the small image (`/darwin`), and the system image that `./bench ramdisk` sends |
| `fw-*/` | The phone's firmware as the images of a boot take it (not used yet on this branch); `pull-firmware.sh` reads it again off the phone |
| `BUILDING.md` | How to build, and how to boot the phone |
| `.github/workflows/build.yml` | The CI: what is kept here makes what it says, and the kernel and the UEFI are built, on every push |

## Building, running

See [BUILDING.md](BUILDING.md). In short: `docker/run.sh` makes the build container once; `./build.sh` builds the kernel,
the loader and the UEFI; then, in `build/hakios-xnu-kernel/`, the kernel repository's own `./bench` starts the loader with
`fastboot boot`, sends the kernel and brings its log back. The phone needs an unlocked bootloader (one that takes
`fastboot boot`) and USB debugging; a run needs no root and writes nothing to the phone's storage.

## Status

What a build of this branch does on the phone (PJZ110, Android 16; seen 2026-12-29):

| Area | | State |
| --- | :-: | --- |
| Boot | ✓ | `fastboot boot boot.img`: the phone's UEFI, then the loader on USB (`./bench enter`: seven seconds in all; its log `display 1440 x 3168 at fc800000`, `platform dodge`), and the kernel from USB. A plain run starts the kernel on the last prime core (`bootcpu=7` in `boot { }`): the loader keeps its own core and answers the host while the kernel runs (`./bench screenshot`, the live log), and fifteen minutes of it end in the loader with no panic. A session with the kernel on the loader's own core (`cpus=8` without `bootcpu=`) stopped feeding the watchdog between five and nine minutes in and the phone reset (2026-12-30): not yet looked into |
| The kernel | ✓ | `Darwin Kernel Version 12377.121.6`, from the `darwin` branch at its pin: one core, and all eight -- the others started through PSCI (`psci CPU_ON cpu 1..7`, `GenericARMPE: all 8 processors are running (RRRRRRRR)`); back in the loader when the run's time is up, no panic |
| Display | ✓ | The UEFI's framebuffer is the panel: the kernel's console on 1440 x 3168 (`MiniIOMobileFramebuffer: display 828x1792 on a panel of 1440x3168`) |
| The two prime cores | ✓ | A second cluster (MPIDR 0x10000 and 0x10100: `cpu@10000`, `cpu@10100` of the phone's tree) that `core-shift` alone cannot name: `core-mpidrs` in `soc.dtsi` names them, the loader takes the cores by number (`cores for the kernel, in the order it takes them: 0 100 200 300 400 500 10000 10100`) and the kernel starts them (`psci CPU_ON cpu 6 (MPIDR 0x10000)`, `GenericARMCPU: cpu 7 (phys id 0x10100) registered`). The kernel starts on one too (`bootcpu=6`: `the kernel will run on core 10000 (this is core 0)`, `cpu 0 (phys id 0x10000) registered`, then the others by their distance: `10000 10100 500 400 300 200 100` -- the core the loader keeps is not the kernel's). The second patch of `kernel/series`, with a host test of its own (`workbench/uefi_fdt_test`, `qcom_fdt_two_clusters`) |
| iOS 27.2 | ✓ | From RAM: `./bench ramdisk` sends the system image (4.2 GB, `tools/ios-build.sh` makes it of the 24B119 IPSW for iPhone12,1), `./bench run` the kernel, the small image and the identity. `=== init: process 1, started as /darwin/sbin/init ===`, `=== 35 checks, 0 failed ===`, `Darwin Bootstrapper Version 7.0.0` (iOS 27.2's launchd), `Returned from calling the FIPS_POST function in the corecrypto.dylib: result = true`, `(boot) <Notice>: Early boot complete. Continuing system boot.`, `exec: SpringBoard gets DYLD_INSERT_LIBRARIES=...`, `exec: backboardd gets ...`, `MiniIOMobileFramebuffer: opened by backboardd[37]`, `fps: 61 frames, 60.0 a second while moving` -- the lock screen, drawn on the processor; five minutes of it, then back in the loader with no panic. Drawn in software (no GPU driver on this branch yet); with no touch and no keys, the lock screen is where it stays |
| Touch | ✓ | The first feature listed: a Synaptics S3910 (TouchComm) on the SoC's pins driven by hand, GPIO SPI mode 0 (`touch { }` of `board.dts`; `touch-synaptics` of the kernel, with the third patch of `kernel/series`: the S3910's power wiring -- the I/O rail by RPMh, the analog rail by a PMIC's GPIO through the SPMI arbiter --, its TouchComm version 1 framing, and its answer to a command in the ok status). Its I/O rail: `synaptics: regulator ldob4 at 0x40800: 1800 mV`; its analog rail: `the analog supply's GPIO, peripheral 0x98a: channel 662 ... switched on; its registers now: 02 01 04 00 80 01 80`; the chip's own words: `identify: TouchComm version byte 0x1, mode 1 (application), part "S3910PA0B0-15.2."`, `app info: version 0x1 status 0 max_x 14399 max_y 31679 max_objects 10`, `touch report config is the counted five-byte format (128 bytes of 128)`, `touchscreen ready, 14399x31679, ten contacts; polling IRQ gpio162 at 125 Hz`. With it, iOS 27.2 runs for fifteen minutes (900 s, the kernel on core 6 and on core 7) and ten (a plain run: `./bench run` with the board's own arguments) and comes back to the loader with no panic, `./bench screenshot` during the runs showing the lock screen. A finger's report has not been read off a log yet: the runs had nobody at the screen (touchscreen=1 posts them; `touchscreen=-1` logs them) |
| Brightness and the panel's readout | ✓ | The panel's brightness over DSI (MIPI DCS: `backlight=1` looks, `backlight=2` writes; `backlight=2` is one of the board's arguments) and the display driver following the panel's readout (`display-scan`, listed: frames go to the panel between its readouts). What stood between: the display clock controller's registers were mapped 0x4000 bytes, and on the SM8750 its power switch (0x9000) and its clocks (0x8004 and on) lie past that -- every read of them was a read of the next mapping, so the panel's readout was "without power" and the DSI controller "off or without a clock" (the fourth patch of `kernel/series` maps it whole); and `gcc-disp-ahb-cbcr` was 0 in `soc.dtsi` ("none on this SoC", as the port on the main kernel's tree had it): Linux's `gcc-sm8750.c` has it at 0x27004. Seen: `display: gcc disp_ahb_cbcr (0x127004) = 0x88000003`, `dispcc mdss_core_gdscr (0xaf09000) = 0xfa22f800`, `backlight: dcs: DSI controller at 0xae94000: version 2.9 (0x20090000), ctrl 0x1f5 (on, command)`, `backlight: dcs: the panel's brightness is ours: 1 to 4094, 2 bytes MSB first, command mode`, `darwin-brightness: backboardd: BrightnessSystemClient: setProperty:forKey: ours`, and `MiniIOMobileFramebuffer: panel scan: a refresh every 16556 us, read out in 6864 us (2166 ns a line): frames go to the panel between its readouts, the window server's refresh is the panel's`. With it iOS 27.2 runs ten minutes (a plain run) and comes back to the loader with no panic, `./bench screenshot` during the run showing the lock screen. The light of the panel itself is for eyes at it: the runs were read off the log |
| Everything else | -- | The keys (the PMIC's power-on block and a PMIC GPIO: `buttons-pmic`), Wi-Fi, Bluetooth, the audio DSP, the GPU and the cameras come after, each their own commit |

"Seen on a phone" is said only of what was: each row's words are in the run's log.
