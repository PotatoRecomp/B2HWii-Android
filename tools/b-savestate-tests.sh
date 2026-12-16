#!/bin/bash
# Host checks of the save states (runtime/src/hle/savestate), Linux or WSL with g++:
#  1. runtime/tests/savestate_format_tests.cpp: the file format and the engine's pure checks (header refusals,
#     chunks, the sparse RAM image, the guest stack chain, park matching, park notes, a whole file through zstd);
#  2. tools/b-ax-mix-test in its savestate mode: the AX DSP state saved after a few frames, other frames played
#     over it, then loaded with the guest images: the same frames must give the same mails, speaker blocks and
#     guest bytes (the working tree's ax_mix.cpp, its reference build from REF).
# Run from the repository root:  bash tools/b-savestate-tests.sh <third_party dir> [out dir] [ref revision]
# From a Windows checkout (CRLF):  bash <(tr -d '\r' < tools/b-savestate-tests.sh) /mnt/f/.../third_party
# (WSL's git cannot read a Windows worktree: set REF_DIR to a folder holding the reference ax_* files.)
set -e
root=$(pwd)
tp=${1:?third_party directory (deps/zstd, deps/xxhash)}
out=${2:-${TMPDIR:-/tmp}/b-savestate-tests}
ref=${3:-HEAD}
mkdir -p "$out/zstd"

echo "== format tests"
objs=()
for f in "$tp"/deps/zstd/lib/common/*.c "$tp"/deps/zstd/lib/compress/*.c "$tp"/deps/zstd/lib/decompress/*.c; do
    o="$out/zstd/$(basename "$f" .c).o"
    [ -f "$o" ] || gcc -O2 -w -DZSTD_DISABLE_ASM -DZSTD_MULTITHREAD=0 -c "$f" -o "$o"
    objs+=("$o")
done
g++ -std=c++17 -O1 -w -DXXH_INLINE_ALL -I"$root/runtime/src" -I"$tp/deps/xxhash" -I"$tp/deps/zstd/lib" \
    "$root/runtime/tests/savestate_format_tests.cpp" "${objs[@]}" -o "$out/savestate_format_tests"
"$out/savestate_format_tests"

echo "== AX DSP state round trip"
here="$root/tools/b-ax-mix-test"
mkdir -p "$out/ax/ref/hle/audio"
for f in ax_dsp.h ax_internal.h ax_mix_kernels.h ax_memory.cpp ax_mix.cpp; do
    if [ -n "$REF_DIR" ]; then
        cp "$REF_DIR/$f" "$out/ax/ref/hle/audio/$f"
    else
        git -C "$root" show "$ref:runtime/src/hle/audio/$f" > "$out/ax/ref/hle/audio/$f"
    fi
done
for v in ref new; do
    dir=$([ $v = ref ] && echo "$out/ax/ref" || echo "$root/runtime/src")
    {
        echo "#include \"$here/unit_prelude.h\""
        echo "#include \"$dir/hle/audio/ax_memory.cpp\""
        echo "#include \"$dir/hle/audio/ax_mix.cpp\""
        echo "#include \"$here/unit_entry.inc\""
    } > "$out/ax/unit_$v.cpp"
done
cxx="g++ -std=c++20 -O2 -g0 -pthread -w"
inc="-I$here/stub -I$root/runtime/include -DAX_TEST_COEF_DIR=\"$root/runtime/assets/dsp\""
$cxx $inc -DAxDspHle=AxDspHleRef -DAxMixKernels=AxMixKernelsRef -c "$out/ax/unit_ref.cpp" -o "$out/ax/unit_ref.o" &
$cxx $inc -c "$out/ax/unit_new.cpp" -o "$out/ax/unit_new.o"
wait
$cxx $inc -I"$root/runtime/src" -c "$here/axtest.cpp" -o "$out/ax/axtest.o"
$cxx "$out/ax/axtest.o" "$out/ax/unit_ref.o" "$out/ax/unit_new.o" -o "$out/ax/axtest"
"$out/ax/axtest" savestate 200 1
