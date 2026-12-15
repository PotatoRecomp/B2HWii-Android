#!/bin/bash
# Builds and runs the Proportional HUD arithmetic test (aurora/lib/gx/fill2d.hpp) on the host, and checks that
# aurora10's copy of the header is the same. Needs g++ or clang++ (CXX); from a Windows worktree, run it under WSL.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/b-fill2d-test
mkdir -p "$out"
cmp -s "$root/aurora/lib/gx/fill2d.hpp" "$root/aurora10/lib/gx/fill2d.hpp" ||
    { echo "aurora10/lib/gx/fill2d.hpp differs from aurora's"; exit 1; }
${CXX:-g++} -std=c++20 -O2 -Wall -Wextra -I"$root/aurora/lib/gx" "$here/fill2dtest.cpp" -o "$out/fill2dtest"
"$out/fill2dtest"
