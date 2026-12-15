#!/bin/bash
# Builds tools/b-ax-sync-test against the working tree's native and runs it, then builds mutants of the
# native (a copy edited with sed), each of which must fail. Linux or WSL, g++ (or CXX).
#   ./run.sh main.dol [frames=4000] [seed=1]
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
dol=${1:-$root/assets/basara-heroes/sys/main.dol}
frames=${2:-4000}
seed=${3:-1}
out=${TMPDIR:-/tmp}/b-ax-sync-test
mkdir -p "$out/runtime/src/hle/audio"
cxx="${CXX:-g++} -std=c++20 -O2 -g0"
$cxx -I"$here/stub" -I"$here/../b-native-test/stub" "$here/synctest.cpp" -o "$out/synctest"
"$out/synctest" "$dol" "$frames" "$seed"
# Mutants: one edit each to the native; the check must catch every one.
mutants=(
  's/{0x80662D04u, 0x52}/{0x80662D04u, 0x54}/'                     # a depop pair crossed
  's/if (L32(f.Sda(kCyclesMax)) > cycles)/if (L32(f.Sda(kCyclesMax)) >= cycles)/'  # budget off by one
  's/Copy(src, dst, 0x7A, 4);\r\?$/Copy(src, dst, 0x7A, 2);/'      # the position comes back short
  's/std::memset(f.itd + (L32(v + 0x24) - f.itdGuest), 0, kItdSize);/std::memset(f.itd + (L32(v + 0x24) - f.itdGuest), 0, 0x20);/'
  's/{30u, 2u, 20u, 22u, 24u, 26u, 28u, 0u}/{30u, 2u, 20u, 22u, 24u, 26u, 26u, 0u}/'  # a remote cycle term
  's/                    S16(pb + 0x10, 0);/                    (void)pb;/'  # an over-budget voice left on
  's/0x10000u - 0x8000u/0x10000u - 0x7E00u/'                       # SRC rounding
  's/+ f.max \* 0x258u + lessDspCycles + 0x20u/+ f.max * 0x258u + 0x20u/'  # r3 ignored
  's/if (flags \& 0x40u) {/if (flags \& 0x20u) {/'                  # the mix-block branches swapped
  's/Copy(dst, src, 0x14, 0x30);/Copy(dst, src, 0x14, 0x2E);/'    # the address block short
)
n=0
for m in "${mutants[@]}"; do
  n=$((n+1))
  sed "$m" "$root/runtime/src/hle/audio/ax_sync_native.cpp" > "$out/runtime/src/hle/audio/ax_sync_native.cpp"
  if cmp -s "$root/runtime/src/hle/audio/ax_sync_native.cpp" "$out/runtime/src/hle/audio/ax_sync_native.cpp"; then
    echo "mutant $n: the edit did not apply"; exit 1
  fi
  sed "s#../../runtime/src/hle/audio/ax_sync_native.cpp#$out/runtime/src/hle/audio/ax_sync_native.cpp#" "$here/synctest.cpp" > "$out/mutant.cpp"
  $cxx -I"$here/stub" -I"$here/../b-native-test/stub" -I"$here" "$out/mutant.cpp" -o "$out/mutant" 2>/dev/null
  if "$out/mutant" "$dol" 300 "$seed" > "$out/mutant.txt"; then
    echo "mutant $n: NOT caught ($m)"; exit 1
  fi
  echo "mutant $n caught: $(grep '^native' "$out/mutant.txt")"
done
