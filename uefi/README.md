# uefi/

[Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) for the OnePlus 13 at its pinned revision (`BASE`), as
`apply.sh` makes it: the port's own files (`overlay/`: XnuLoader, the stage that starts the loader), then the patches, each
by what it changes.

| File | What |
| --- | --- |
| `BASE` | The upstream commit the patches were made on. Upstream carries the phone's platform package itself (`Platforms/OnePlus/dodgePkg`) and its device tree (`Resources/DTBs/dodge.dtb`) |
| `SUBMODULES` | The submodules the build needs, at BASE's commits (not `Binaries`: this platform takes none of its drivers) |
| `overlay/` | The port's own files, at their paths in the tree |
| `patches/0001-mu-silicium.patch` | What the port needed of Mu-Silicium's own files: the shim's copy of the payload (`BootShim.S`), the memory map, Sec, the boot manager that starts the loader instead of a menu, the logos |
| `patches/0002-mu-basecore.patch` | The same in Mu_Basecore |
| `apply.sh` | Makes the tree under `build/Mu-Silicium` |
| `build.sh` | The firmware in the container: `build/uefi/{SILICIUM_UEFI.fd, BootShim.bin, device-tree.dtb}` |
| `export.sh` | The changes of a tree saved back into this directory |

The firmware has the vendor's drivers and the phone's device tree: it is built, never committed. The shim is built once more
with the payload address of this phone's memory map, `0xF0000000` (`PAYLOAD_BASE` of `docker/env.sh`), where it copies what
follows it in a boot image; the firmware's volume goes to `0xA7100000`, 3 MB (`uefi { }` of `board.dts`).
