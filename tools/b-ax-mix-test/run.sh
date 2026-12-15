#!/bin/bash
# Builds tools/b-ax-mix-test against a reference revision of runtime/src/hle/audio and runs it. Needs git
# and g++ (or CXX); from a Windows worktree under WSL, extract the reference yourself and pass REF_DIR (a
# folder holding the revision's ax_*.h/.cpp files).
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
base=${1:-133a886}
[ $# -gt 0 ] && shift
out=${TMPDIR:-/tmp}/b-ax-mix-test
mkdir -p "$out/ref/hle/audio"
files="ax_dsp.h ax_internal.h ax_mix_kernels.h ax_memory.cpp ax_mix.cpp"
for f in $files; do
    if [ -n "$REF_DIR" ]; then
        cp "$REF_DIR/$f" "$out/ref/hle/audio/$f"
    else
        git -C "$root" show "$base:runtime/src/hle/audio/$f" > "$out/ref/hle/audio/$f"
    fi
done
for v in ref new; do
    dir=$([ $v = ref ] && echo "$out/ref" || echo "$root/runtime/src")
    {
        echo "#include \"$here/unit_prelude.h\""
        echo "#include \"$dir/hle/audio/ax_memory.cpp\""
        echo "#include \"$dir/hle/audio/ax_mix.cpp\""
        echo "#include \"$here/unit_entry.inc\""
    } > "$out/unit_$v.cpp"
done
cxx="${CXX:-g++} -std=c++20 -O2 -g0 -pthread -w ${AXFLAGS}"
inc="-I$here/stub -I$root/runtime/include -DAX_TEST_COEF_DIR=\"$root/runtime/assets/dsp\""
$cxx $inc -DAxDspHle=AxDspHleRef -DAxMixKernels=AxMixKernelsRef -c "$out/unit_ref.cpp" -o "$out/unit_ref.o" &
$cxx $inc -c "$out/unit_new.cpp" -o "$out/unit_new.o"
wait
$cxx $inc -I"$root/runtime/src" -c "$here/axtest.cpp" -o "$out/axtest.o"
$cxx "$out/axtest.o" "$out/unit_ref.o" "$out/unit_new.o" -o "$out/axtest"
"$out/axtest" "$@"
