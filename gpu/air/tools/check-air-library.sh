#!/bin/bash
# check-air-library.sh: what to look at in what mk-mesa-air-linux.sh built, before any of it goes into an image. Read-only.
#
#   LLVM=/usr/lib/llvm-20/bin check-air-library.sh OUT_DIR [DRIVER_DIR]
#
# OUT_DIR is mk-mesa-air-linux.sh's out: libdarwin-air.dylib, and air_run when it built. Each must be a thin Mach-O
# whose header says arm64e (0x80000002: the library is arm64 code named arm64e afterwards, the way
# components/metal/tools/mk-mesa26-linux.sh makes it, which dyld takes in an arm64e process with chained fixups and
# refuses with classic binding opcodes), signed. The library must carry the install name it has on the device, link
# nothing outside the system's, say DarwinGPU and not AnnibaleGPU, export rwa_* (the interface of
# tools/mesa/air/air_metal.h), and not read CTR_EL0, which traps at EL0 under XNU. With DRIVER_DIR (K90's Metal
# driver as stage-k90.py brings it over), every rwa_* name its sources look up by name must be exported: the two
# are a pair, and a name the library lacks is a NULL the driver calls.
#
# Needs LLVM's llvm-objdump and llvm-nm, and python3. Everything wrong is said; exit 1 if anything is.
set -e
OUT=${1:?out directory of mk-mesa-air-linux.sh}
DRIVER=${2:-}
LLVM=${LLVM:-/usr/lib/llvm-20/bin}
LIB=$OUT/libdarwin-air.dylib
[ -f "$LIB" ] || { echo "check-air-library.sh: no $LIB" >&2; exit 2; }
bad=0
wrong() { echo "  WRONG: $*" >&2; bad=1; }
show() { echo "  $*"; }
headers() { "$LLVM/llvm-objdump" --macho --private-headers "$1"; }
commands() { headers "$1" | grep -oE 'LC_[A-Z_]+' | sort -u | tr '\n' ' '; }
# name after "cmd LC_...": the install name, the libraries loaded
after() { headers "$2" | awk -v c="$1" '$2==c{on=1; next} on && $1=="name"{print $2; on=0}'; }

for f in "$LIB" "$OUT/air_run"; do
	[ -f "$f" ] || continue
	echo "$(basename "$f"): $(stat -c %s "$f") bytes"
	# (the line of values, under llvm-objdump's line of column headings)
	set -- $(headers "$f" | grep -m1 '^MH_MAGIC_64')
	raw=$(python3 - "$f" <<'PY'
import struct, sys
with open(sys.argv[1], 'rb') as fh:
    magic, cputype, cpusubtype, filetype = struct.unpack('<IIII', fh.read(16))
print('magic %#x cputype %#x cpusubtype %#x filetype %d' % (magic, cputype, cpusubtype, filetype))
PY
)
	show "header: $1 $2 $3 $4 $5 ($raw)"
	case "$raw" in
		"magic 0xfeedfacf cputype 0x100000c cpusubtype 0x80000002 filetype 6") [ "$f" = "$LIB" ] || wrong "air_run is not an executable";;
		"magic 0xfeedfacf cputype 0x100000c cpusubtype 0x80000002 filetype 2") [ "$f" = "$LIB" ] && wrong "the library is not a dylib";;
		*) wrong "not a thin arm64e Mach-O of the expected kind";;
	esac
	c=$(commands "$f")
	show "load commands: $c"
	for need in LC_DYLD_CHAINED_FIXUPS LC_CODE_SIGNATURE LC_UUID LC_BUILD_VERSION; do
		case " $c " in *" $need "*) ;; *) wrong "no $need";; esac
	done
	case " $c " in *" LC_DYLD_INFO"*|*" LC_DYLD_INFO_ONLY"*) wrong "classic binding opcodes (LC_DYLD_INFO): dyld refuses them in an arm64e process";; esac
	show "loads: $(after LC_LOAD_DYLIB "$f" | tr '\n' ' ')"
	for dylib in $(after LC_LOAD_DYLIB "$f"); do
		case "$dylib" in /usr/lib/*|/System/Library/*) ;; *) wrong "loads $dylib, which is not the system's";; esac
	done
	headers "$f" | awk '/LC_BUILD_VERSION/{on=1; next} on && ($1=="platform"||$1=="minos"||$1=="sdk"){printf "  %s %s", $1, $2} on && $1=="ntools"{print ""; on=0}' | sed 's/^/build:/' | grep . || true
done
id=$(after LC_ID_DYLIB "$LIB")
[ "$id" = /darwin/lib/libdarwin-air.dylib ] || wrong "install name is '$id', not /darwin/lib/libdarwin-air.dylib"
show "install name: $id"
	case "$(headers "$LIB" | grep -m1 '^MH_MAGIC_64')" in *NOUNDEFS*) ;; *) wrong "the library has undefined symbols beyond those of the libraries it loads";; esac

if ! python3 - "$LIB" <<'PY'
import struct, sys
data = open(sys.argv[1], 'rb').read()
words = struct.unpack('<%dI' % (len(data) // 4), data[:len(data) // 4 * 4])
reads = sum((word & 0xffffffe0) == 0xd53b0020 for word in words)     # mrs xN, ctr_el0
print('  reads of CTR_EL0 (mrs xN, ctr_el0), by encoding, in the whole file: %d' % reads)
print('  says DarwinGPU: %s; says AnnibaleGPU: %s' % (b'DarwinGPU' in data, b'AnnibaleGPU' in data))
sys.exit(0 if reads == 0 and b'DarwinGPU' in data and b'AnnibaleGPU' not in data else 1)
PY
then wrong "the library reads CTR_EL0, or does not say DarwinGPU, or still says AnnibaleGPU (above)"; fi

"$LLVM/llvm-nm" -gU "$LIB" | awk '{ print $NF }' | LC_ALL=C sort > "$OUT/exports-rwa.txt"
exports=$(grep -c '^_rwa' "$OUT/exports-rwa.txt" || true)
show "exports: $exports rwa_* names (out/exports-rwa.txt)"
[ "$exports" -gt 0 ] || wrong "no rwa_* exported at all"
grep -qx _rwa_compute_get_reflection "$OUT/exports-rwa.txt" || wrong "_rwa_compute_get_reflection is not exported"

if [ -n "$DRIVER" ]; then
	# what the driver asks the library for by name: every "rwa_..." string literal of its sources
	missing=$(grep -rhoE '"rwa_[a-z0-9_]+"' "$DRIVER" | tr -d '"' | LC_ALL=C sort -u |
		awk 'NR == FNR { exported[$0] = 1; next } !exported["_" $0]' <(grep '^_rwa' "$OUT/exports-rwa.txt") -)
	wanted=$(grep -rhoE '"rwa_[a-z0-9_]+"' "$DRIVER" | tr -d '"' | LC_ALL=C sort -u | wc -l)
	show "driver: $wanted rwa_* names looked up by name under $DRIVER"
	if [ -n "$missing" ]; then wrong "looked up by the driver and not exported: $(echo $missing)"; fi
fi
[ $bad = 0 ] || { echo "check-air-library.sh: not everything is as it should be" >&2; exit 1; }
echo "check-air-library.sh: as it should be"
