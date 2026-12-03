#!/usr/bin/env bash
# Collects the PGO counters an instrumented build (tools\b-pgo.ps1 -Step gen) wrote on one or more
# phones and merges them, weighted per phone, into the profile the release build uses.
#   bash tools/b-pgo-collect.sh pull SERIAL NAME   every Logs/*/log/libmain.profraw of the app on the phone
#                                                  -> generated/b/pgo/raw/NAME_<run>.profraw (gzip over adb)
#   bash tools/b-pgo-collect.sh merge [NAME=W ...] all raw profiles -> generated/b/pgo/libmain_<date>.profdata,
#                                                  a phone's runs weighted W (a slow phone runs few frames:
#                                                  weighting it lets its frameskip and catch-up paths count)
# Then build with it: copy it to generated\b\pgo\libmain.profdata and run tools\b-pgo.ps1 -Step use.
# ADB and PROFDATA override the tools; ANDROID_NDK names the NDK (28.2 by default).
set -eu
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."
ADB=${ADB:-adb}
NDK=${ANDROID_NDK:-${LOCALAPPDATA:-}/Android/Sdk/ndk/28.2.13676358}
PROFDATA=${PROFDATA:-$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-profdata.exe}
RAW=generated/b/pgo/raw
mkdir -p "$RAW"
case "${1:-}" in
pull)
    serial=$2; name=$3
    # pgo_dump.cpp writes to BASARA_LOG_DIR: the run's log folder in /sdcard/Basara2Heroes[-Beta] with
    # "All files access", or in the app's data dir without it.
    files=$("$ADB" -s "$serial" shell 'ls /sdcard/Basara2Heroes*/Logs/*/log/libmain.profraw /sdcard/Android/data/com.shiinobu.basara*/files/Logs/*/log/libmain.profraw 2>/dev/null' | tr -d '\r')
    [ -n "$files" ] || { echo "no libmain.profraw on $serial"; exit 1; }
    for f in $files; do
        run=$(echo "$f" | sed -E 's|.*/Logs/([^/]+)/log/.*|\1|')
        out="$RAW/${name}_${run}.profraw"
        [ -s "$out" ] && { echo "have $out"; continue; }
        "$ADB" -s "$serial" exec-out "gzip -c -1 '$f'" > "$out.gz"
        gzip -d -f "$out.gz"
        echo "pulled $out ($(du -h "$out" | cut -f1))"
    done
    ;;
merge)
    shift
    ls "$RAW"/*.profraw >/dev/null
    out=generated/b/pgo/libmain_$(date +%Y%m%d-%H%M).profdata
    inputs=()
    for f in "$RAW"/*.profraw; do
        w=1
        for spec in "$@"; do
            case "$(basename "$f")" in "${spec%%=*}"_*) w=${spec#*=} ;; esac
        done
        inputs+=("-weighted-input=$w,$f")
    done
    "$PROFDATA" merge -o "$out" "${inputs[@]}"
    # A file-local function's key starts with its source file, and the runtime's unity files sit in
    # the instrumented tree (android-build-pgogen), so such keys never matched the release tree
    # (android-build) and those functions built without the profile. Their contents are the same in
    # both trees: the keys are moved to the release tree's.
    "$PROFDATA" merge --text "$out" -o "$out.txt"
    sed -i -e 's#/generated/android-build-pgogen/#/generated/android-build/#g' \
           -e 's#\\generated\\android-build-pgogen\\#\\generated\\android-build\\#g' "$out.txt"
    "$PROFDATA" merge "$out.txt" -o "$out"
    rm -f "$out.txt"
    "$PROFDATA" show "$out" | tail -3
    echo "$out"
    ;;
*)
    sed -n 2,10p "$0"; exit 1
    ;;
esac
