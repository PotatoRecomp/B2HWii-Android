#!/bin/bash
# Builds tools/b-stretch-sim against a reference revision of the stretcher and runs it. Needs git and g++
# (or CXX); from a Windows worktree under WSL, extract the reference yourself and pass REF_DIR instead.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
base=${1:-133a886}
[ $# -gt 0 ] && shift
out=${TMPDIR:-/tmp}/b-stretch-sim
mkdir -p "$out"
if [ -n "$REF_DIR" ]; then
    cp "$REF_DIR/audio_stretcher.cpp" "$out/ref_audio_stretcher.cpp"
    cp "$REF_DIR/audio_stretcher.h" "$out/ref_audio_stretcher.h"
else
    git -C "$root" show "$base:runtime/src/audio_stretcher.cpp" > "$out/ref_audio_stretcher.cpp"
    git -C "$root" show "$base:runtime/include/audio_stretcher.h" > "$out/ref_audio_stretcher.h"
fi
sed -i 's/#include "audio_stretcher.h"/#include "ref_audio_stretcher.h"/' "$out/ref_audio_stretcher.cpp"
cxx="${CXX:-g++} -std=c++20 -O2 -g0"
$cxx -c "$out/ref_audio_stretcher.cpp" -DAudioStretcher=RefAudioStretcher -DAudioRateConverter=RefAudioRateConverter     -I"$out" -o "$out/ref.o"
$cxx -c "$root/runtime/src/audio_stretcher.cpp" -I"$root/runtime/include" -o "$out/new.o"
$cxx -c "$here/sim.cpp" -I"$out" -I"$root/runtime/include" -o "$out/sim.o"
$cxx "$out/sim.o" "$out/ref.o" "$out/new.o" -o "$out/sim"
"$out/sim" "$@"
