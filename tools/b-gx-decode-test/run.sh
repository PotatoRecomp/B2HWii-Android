#!/bin/bash
# Builds and runs the GX decode memo test (aurora/lib/gx/decode_memo.hpp) on the host, and checks that aurora10's
# copy of the header is the same. Needs g++ or clang++ (CXX); from a Windows worktree, run it under WSL.
# XXHASH_DIR (a directory holding xxhash.h; the main clone's third_party/deps/xxhash by default when present) adds the
# host micro-benchmark of what the memos replace (x86 timings, not a phone's).
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/b-gx-decode-test
mkdir -p "$out"
cmp -s "$root/aurora/lib/gx/decode_memo.hpp" "$root/aurora10/lib/gx/decode_memo.hpp" ||
    { echo "aurora10/lib/gx/decode_memo.hpp differs from aurora's"; exit 1; }
xx=${XXHASH_DIR:-$root/../B2HWii-opt/third_party/deps/xxhash}
extra=()
if [ -f "$xx/xxhash.h" ]; then
    extra=(-DWITH_XXHASH -I"$xx")
fi
${CXX:-g++} -std=c++20 -O2 -Wall -Wextra -I"$root/aurora/lib/gx" "${extra[@]}" "$here/decodetest.cpp" -o "$out/decodetest"
"$out/decodetest"
