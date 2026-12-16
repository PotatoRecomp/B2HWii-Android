#!/usr/bin/env python3
"""Save states: checks the generated code at every call a parked guest thread waits in.

A save state is loaded into this process's own parked host frames (runtime/src/hle/savestate/savestate_core.cpp):
each parked thread gets its saved registers in its fiber record, and that is only right if every translated
frame on its chain reloads all its register locals from ctx after the call it is parked in. The translator
makes a call that can reach a thread switch a full synchronization fence (RequiresCompleteContext, propagated
to every caller), so this should always hold; this tool shows it for the sites a game really parks at.

Input: the census lines a save or a refused request writes to console.log ("savestate:   thread ... note kind
K lr L ... callers A B C"), or return addresses on the command line. For each return address it finds the
translated call that returns there (ctx->lr = 0x...u; then the call) in the generated shards and compares the
registers reloaded after the call with the function's register locals.

  python tools/b-savestate-sites.py <generated/build_shards/base_common> console.log
  python tools/b-savestate-sites.py <shards> 80151420 8040732C 804074A4

FULL: every local reloaded. PARTIAL: some kept in host locals across the call (a load would leave this
process's values in them: report it). NONE: no translated call returns there (a native frame, e.g. the main
loop or an HLE wrapper: check its host locals by hand).
"""
import os
import re
import sys

CALL = re.compile(r"InvokeDirectCpu<|MKW_STATIC_TRANSLATED_CALL\(|InvokeIndirectCpu\(|InvokeIndirectJump\(|InvokeGuestCallback\(")
FUNC = re.compile(r'^extern "C" void (func_[0-9A-Fa-f]{8})\(')
LOCAL = re.compile(r"^\s+(?:uint32_t|PPC_FPR) (r\d+|f\d+|cr|xer|ctr) = ctx->")
RELOAD = re.compile(r"^\s+(r\d+|f\d+|cr|xer|ctr) = ctx->(?:gpr|fpr|cr|xer|ctr)")
CENSUS = re.compile(r"savestate:\s+thread ([0-9A-F]{8}).*note kind (\d+) lr ([0-9A-F]{8}).*?callers((?: [0-9A-F]{8})*)")


def load_shards(folder):
    files = {}
    for name in sorted(os.listdir(folder)):
        if name.endswith(".cpp"):
            with open(os.path.join(folder, name), encoding="utf-8", errors="replace") as f:
                files[name] = f.read().split("\n")
    return files


def check(files, addr):
    needle = "ctx->lr = 0x%08Xu;" % addr
    results = []
    for name, lines in files.items():
        for i, line in enumerate(lines):
            if needle not in line:
                continue
            # The function and its register locals.
            func, start = "?", 0
            for j in range(i, -1, -1):
                m = FUNC.match(lines[j])
                if m:
                    func, start = m.group(1), j
                    break
            local = set()
            for j in range(start + 1, min(start + 200, i)):
                m = LOCAL.match(lines[j])
                if m:
                    local.add(m.group(1))
                elif lines[j].startswith("    goto "):
                    break
            # The call, then the reloads right after it.
            call = None
            for j in range(i + 1, min(i + 60, len(lines))):
                if CALL.search(lines[j]):
                    call = j
                    break
            if call is None:
                results.append((name, func, "NO CALL", lines[i].strip()))
                continue
            reloaded = set()
            for j in range(call + 1, min(call + 80, len(lines))):
                m = RELOAD.match(lines[j])
                if m:
                    reloaded.add(m.group(1))
                elif lines[j].strip():
                    break
            missing = sorted((local - reloaded) - {"ctr", "xer"}, key=lambda r: (r[0], int(r[1:]) if r[1:].isdigit() else -1))
            verdict = "FULL" if not missing else "PARTIAL (kept: %s)" % " ".join(missing)
            results.append((name, func, verdict, lines[call].strip()))
    return results


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    files = load_shards(sys.argv[1])
    sites = []  # (address, what)
    if os.path.isfile(sys.argv[2]):
        with open(sys.argv[2], encoding="utf-8", errors="replace") as f:
            for line in f:
                m = CENSUS.search(line)
                if not m:
                    continue
                thread, kind, lr, callers = m.group(1), int(m.group(2)), int(m.group(3), 16), m.group(4).split()
                if kind == 4 or lr == 0:
                    continue  # never ran / no note
                sites.append((lr, "thread %s waits (kind %d)" % (thread, kind)))
                for c in callers:
                    sites.append((int(c, 16), "thread %s caller" % thread))
    else:
        sites = [(int(a, 16), "argument") for a in sys.argv[2:]]
    seen = set()
    bad = 0
    for addr, what in sites:
        if addr in seen:
            continue
        seen.add(addr)
        results = check(files, addr)
        if not results:
            print("%08X  NONE  (%s): no translated call returns here" % (addr, what))
            continue
        for name, func, verdict, call in results:
            print("%08X  %s  %s in %s (%s): %s" % (addr, verdict, func, name, what, call))
            if verdict != "FULL":
                bad += 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
