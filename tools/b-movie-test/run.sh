#!/bin/bash
# Builds tools/b-movie-test against the working tree's hle/basara_movie_native.cpp and basara_movie_kernel.h, with
# the translated functions copied out of the generated shards, and runs it: x86-64 with clang++ (or CXX), and
# AArch64 with the NDK's clang (a static binary, run under qemu-aarch64-static; WSL runs the Windows clang.exe).
# Linux or WSL.
#   ./run.sh [trials=200000] [seed=1]
# SHARDS: the generated shards (default /mnt/f/basara_work/B2HWii-opt/generated/build_shards/base_common);
# DOL: main.dol (default /mnt/f/basara_work/B2HWii-opt/assets/basara-heroes/sys/main.dol);
# NDK: the NDK root as seen from WSL (default /mnt/e/Installers/andr_1/ndk/28.2.13676358); NO_ARM=1 skips AArch64.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
trials=${1:-200000}
seed=${2:-1}
shards=${SHARDS:-/mnt/f/basara_work/B2HWii-opt/generated/build_shards/base_common}
dol=${DOL:-/mnt/f/basara_work/B2HWii-opt/assets/basara-heroes/sys/main.dol}
out=${TMPDIR:-/tmp}/b-movie-test
mkdir -p "$out"
# The IDCT dispatch, the AAN transform and its column passes (every function in the table at 804A75B0); the
# coefficient decoders (non-intra, intra).
funcs="804275DC 80427B0C 8042827C 80428280 80428394 8042840C 8042853C 80428590 804286B4 80428730 80428864
       804288AC 804289E4 80428A48 80428B7C 80428C28 804232D4 8041C674"
python3 -I "$here/extract.py" "$shards" "$out/translated.inc" $funcs
# The shards' optimization and floating-point policy (MKW_TRANSLATED_PPC_FP_OPTIONS, -O2).
fp="-std=c++20 -O2 -g0 -fno-fast-math -ffp-contract=off -w"
cxx=${CXX:-clang++}
$cxx $fp -march=x86-64-v3 -I"$here/stub" -I"$root/runtime/include" -I"$out" "$here/movietest.cpp" -o "$out/movietest-x64"
"$out/movietest-x64" "$dol" "$trials" "$seed"
ndk=${NDK:-/mnt/e/Installers/andr_1/ndk/28.2.13676358}
nclang="$ndk/toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe"
if [ -z "$NO_ARM" ] && [ -x "$nclang" ] && command -v qemu-aarch64-static > /dev/null; then
  w() { wslpath -w "$1"; }
  "$nclang" --target=aarch64-linux-android29 $fp -static -I"$(w "$here/stub")" -I"$(w "$root/runtime/include")" \
    -I"$(w "$out")" "$(w "$here/movietest.cpp")" -o "$(w "$out/movietest-a64")"
  chmod +x "$out/movietest-a64"  # written through \wsl.localhost without the execute bit, which qemu-user needs
  qemu-aarch64-static "$out/movietest-a64" "$dol" "$trials" "$seed" 0  # no timing: qemu's says nothing about a phone
fi
