# kernel/

HakiOS's kernel repository ([hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel)) as the OnePlus 13 needs it
on its `darwin` branch:

| File | What |
| --- | --- |
| `BASE` | The upstream commit the patches were made on (its branch `darwin`) |
| `series` | The patches in their order: each one a feature of the port, and only what had to change in a file the repository has |
| `patches/` | Them |
| `overlay/` | The port's own files, at their paths in the tree (upstream has no device-level drivers: what is new is a file over the tree, not a patch) |
| `apply.sh` | Makes the tree: upstream at `BASE` into `build/hakios-xnu-kernel`, the series applied, the overlay laid over it, and this repository's `board.dts` and `soc.dtsi` as `arch/arm64/boot/dts/dodge/` |

Nothing of upstream is kept here but these patches. `kernel/apply.sh` makes the tree anew each time it is run elsewhere;
a tree the series was applied to already (the digest in its `.dodge-series`) is left as it is. `BUILDING.md` has the build.
