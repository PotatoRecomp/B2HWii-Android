#!/bin/bash
# Builds tools/b-skin-test against the working tree's skinning hook and kernels and runs it: x86-64 with clang++
# (or CXX), and AArch64 with the NDK's clang (a static binary, run under qemu-aarch64-static; WSL runs the
# Windows clang.exe). Then builds mutants of the kernels, each of which must fail. Linux or WSL.
#   ./run.sh [trials=20000] [seed=1] [mutant trials=4000]
# NDK: the NDK root as seen from WSL (default /mnt/e/Installers/andr_1/ndk/28.2.13676358); NO_ARM=1 skips AArch64.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
trials=${1:-20000}
seed=${2:-1}
mtrials=${3:-4000}
out=${TMPDIR:-/tmp}/b-skin-test
mkdir -p "$out"
# The shards' floating-point policy (MKW_TRANSLATED_PPC_FP_OPTIONS, -O2 -fno-slp-vectorize), which
# hle/basara_skinning.cpp shares (MKW_PPC_SEMANTIC_RUNTIME_SOURCES).
fp="-std=c++20 -O2 -g0 -fno-fast-math -ffp-contract=off -fno-slp-vectorize -w"
cxx=${CXX:-clang++}
x64() {  # x64 <source> <hook.cpp> <exe>
  $cxx $fp -march=x86-64-v3 -I"$here/stub" -I"$root/runtime/include" -I"$here" -DSKIN_HOOK_CPP="\"$2\"" "$1" -o "$3"
}
ndk=${NDK:-/mnt/e/Installers/andr_1/ndk/28.2.13676358}
nclang="$ndk/toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe"
w() { wslpath -w "$1"; }
a64() {  # a64 <source> <hook.cpp> <exe>
  "$nclang" --target=aarch64-linux-android29 $fp -static -I"$(w "$here/stub")" -I"$(w "$root/runtime/include")" \
    -I"$(w "$here")" -DSKIN_HOOK_CPP="\"$(w "$2" | sed 's#\\#/#g')\"" "$(w "$1")" -o "$(w "$3")"
  chmod +x "$3"  # written through \\wsl.localhost without the execute bit, which qemu-user needs
}
hook="$root/runtime/src/hle/basara_skinning.cpp"
x64 "$here/skintest.cpp" "$hook" "$out/skintest-x64"
"$out/skintest-x64" "$trials" "$seed"
arm=0
if [ -z "$NO_ARM" ] && [ -x "$nclang" ] && command -v qemu-aarch64-static > /dev/null; then
  arm=1
  a64 "$here/skintest.cpp" "$hook" "$out/skintest-a64"
  qemu-aarch64-static "$out/skintest-a64" "$trials" "$seed" 0  # no timing: qemu's says nothing about a phone
fi

# Mutants: one edit each to a copy of the kernels; the check must catch every one (x86-64, and AArch64 for the
# NEON-only ones).
common=(
  's/        acc = FmaLane<1>(acc, m.c1, v);\r\?$/        acc = FmaLane<0>(acc, m.c1, v);/'        # positions: y lane from x
  's/        V4 acc = Mul(m.c0, XYXY(v));/        V4 acc = FmaLane<0>(Splat(0.0f), m.c0, v);/'          # normals: m1*x, not the guest m1*y
  's/    else if (prev != kNoIndex) end = count - 2u;/    else if (prev != kNoIndex) end = count - 1u;/'  # last two shared
  's/    if (last < prev) end = count - 1u;/    if (last != prev \&\& last != kNoIndex) end = count - 1u;/'  # cr0 GT vs LT
  's/ || Overlaps(mat, kMatrixBytes, dst, dstLength)//'                                        # dst over a matrix
  's/        while (i > 0u \&\& Kernel::Index(first + uint64_t(i) \* ss) == kNoIndex) --i;/        (void)first;/'  # handover on 0xFFFFFFFF
  's/: loadScale < 32u ? PpcPsqPow2Inline(-static_cast<int>(loadScale))/: loadScale < 32u ? PpcPsqPow2Inline(static_cast<int>(loadScale))/'
  's/    if (end == 0u || Kernel::Index(s) == kNoIndex) return out;/    if (end == 0u) return out;/'  # first index 0xFFFFFFFF
  's/        if (i + 1u < end \&\& Kernel::Index(s + ss) == current) {/        if (i + 1u < end) {/'  # pair across a matrix change
  's/                k.Store(d + ds, b);/                k.Store(d + ds, a);/'                         # pair: second result lost
)
neon=(
  's/    bits = vbicq_u32(bits, vandq_u32(tiny, magnitude));//'                                     # no flush below FLT_MIN
  's/    return vcvtq_s32_f32(vminq_f32(vmaxq_f32(v, vdupq_n_f32(lo)), vdupq_n_f32(hi)));/    return vcvtq_s32_f32(v);/'  # no clamp
  's/^inline bool AnyNan(V4 a, V4 b) { return vminvq_u32(.*$/inline bool AnyNan(V4, V4) { return false; }/'  # NaN results kept
)
sse=(
  's/    bits = _mm_andnot_si128(_mm_and_si128(tiny, magnitude), bits);//'
  's/    return _mm_cvttps_epi32(_mm_min_ps(_mm_max_ps(v, _mm_set1_ps(lo)), _mm_set1_ps(hi)));/    return _mm_cvttps_epi32(v);/'
)
mkdir -p "$out/m"
cp "$hook" "$out/m/basara_skinning.cpp"
run_mutant() {  # run_mutant <arch> <sed>
  sed "$2" "$root/runtime/src/hle/basara_skinning_kernel.h" > "$out/m/basara_skinning_kernel.h"
  if cmp -s "$root/runtime/src/hle/basara_skinning_kernel.h" "$out/m/basara_skinning_kernel.h"; then
    echo "mutant ($1): the edit did not apply: $2"; exit 1
  fi
  if [ "$1" = x64 ]; then
    x64 "$here/skintest.cpp" "$out/m/basara_skinning.cpp" "$out/mutant" 2> "$out/mutant-build.txt" || { echo "mutant (x64) did not build: $2"; exit 1; }
    runner=""
  else
    a64 "$here/skintest.cpp" "$out/m/basara_skinning.cpp" "$out/mutant" 2> "$out/mutant-build.txt" || { echo "mutant (a64) did not build: $2"; exit 1; }
    runner=qemu-aarch64-static
  fi
  if $runner "$out/mutant" "$mtrials" "$seed" 0 > "$out/mutant.txt" 2>&1; then
    echo "mutant ($1) NOT caught: $2"; exit 1
  fi
  echo "mutant ($1) caught: $(grep '^native:' "$out/mutant.txt")  [$2]"
}
for m in "${common[@]}" "${sse[@]}"; do run_mutant x64 "$m"; done
if [ $arm = 1 ]; then
  for m in "${neon[@]}"; do run_mutant a64 "$m"; done
fi
echo "all mutants caught"
