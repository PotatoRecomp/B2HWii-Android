#!/usr/bin/env python3
"""Names and sums perf-profile.txt (runtime/src/perf_sampler.cpp, written by the perf test builds and sent with
Send Log).

  b-perf-profile-report.py <perf-profile.txt> [--lib libmain.so | --symbols DIR] [--windows A-B] [--top N]

The library is the unstripped libmain of the same build (the file's header has its build id); --symbols looks
for libmain_<build id>.so in DIR (apk_work/b2h-opt/symbols by default). For each sampled thread: its CPU time
and samples over the chosen windows, the functions by inclusive and by self share, and the heaviest
caller -> callee edges. Functions in libmain (m:<offset>) are named by llvm-nm; translated game code shows as
func_<guest address>.
"""
import argparse
import collections
import os
import re
import shutil
import subprocess
import sys

DEFAULT_SYMBOLS = r'F:\basara_work\apk_work\b2h-opt\symbols'
NM_CANDIDATES = [
    r'E:\Installers\andr_1\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-nm.exe',
    'llvm-nm',
]


def find_nm():
    for c in NM_CANDIDATES:
        if os.path.isfile(c) or shutil.which(c):
            return c
    sys.exit('llvm-nm not found')


def load_symbols(lib):
    """Function start offset -> demangled name (text symbols of the unstripped library)."""
    out = subprocess.run([find_nm(), '--defined-only', '-C', '--no-sort', lib], capture_output=True, text=True,
                         errors='replace', check=True).stdout
    names = {}
    for line in out.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3 and parts[1] in ('t', 'T', 'W', 'w'):
            names.setdefault(int(parts[0], 16), parts[2])
    return names


def parse(path):
    header, windows = '', []
    current = None
    thread = None
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.rstrip('\n')
            if line.startswith('# perf-profile'):
                header = line
            elif line.startswith('== window'):
                m = re.match(r'== window (\d+) at (\d+) s \((\d+) s\)', line)
                current = {'index': int(m.group(1)), 'at': int(m.group(2)), 'seconds': int(m.group(3)),
                           'threads': collections.OrderedDict(), 'process': []}
                windows.append(current)
            elif current is None:
                continue
            elif line.startswith('T '):
                f2 = line.split()
                thread = f2[1]
                kv = dict(zip(f2[2::2], f2[3::2]))
                current['threads'][thread] = {'info': kv, 'F': {}, 'E': {}}
            elif line.startswith('F ') and thread:
                _, s, i, key = line.split(' ', 3)
                current['threads'][thread]['F'][key] = (int(s), int(i))
            elif line.startswith('E ') and thread:
                _, n, a, b = line.split(' ', 3)
                current['threads'][thread]['E'][(a, b)] = int(n)
            elif line.startswith('P '):
                current['process'].append(line[2:])
    return header, windows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('profile')
    ap.add_argument('--lib')
    ap.add_argument('--symbols', default=DEFAULT_SYMBOLS)
    ap.add_argument('--windows', help='first-last window to sum (default all)')
    ap.add_argument('--top', type=int, default=40)
    args = ap.parse_args()

    header, windows = parse(args.profile)
    print(header)
    if args.windows:
        a, _, b = args.windows.partition('-')
        lo, hi = int(a), int(b or a)
        windows = [w for w in windows if lo <= w['index'] <= hi]
    if not windows:
        sys.exit('no windows')
    lib = args.lib
    if lib is None:
        m = re.search(r'build-id ([0-9a-f]+)', header)
        if m:
            candidate = os.path.join(args.symbols, f'libmain_{m.group(1)}.so')
            lib = candidate if os.path.isfile(candidate) else None
    names = load_symbols(lib) if lib else {}
    if not names:
        print('(no unstripped library: libmain functions stay as m:<offset>)')

    def name(key):
        if key.startswith('m:'):
            off = int(key[2:], 16)
            return names.get(off, key)
        return key

    print(f'windows {windows[0]["index"]}-{windows[-1]["index"]}, {sum(w["seconds"] for w in windows)} s')
    threads = collections.OrderedDict()
    for w in windows:
        for t, d in w['threads'].items():
            agg = threads.setdefault(t, {'samples': 0, 'cpu': 0.0, 'F': collections.Counter(),
                                         'S': collections.Counter(), 'E': collections.Counter(), 'ivcsw': 0})
            agg['samples'] += int(d['info'].get('samples', 0))
            agg['cpu'] += float(d['info'].get('cpu_ms', 0))
            agg['ivcsw'] += int(d['info'].get('ivcsw', 0))
            for k, (s, i) in d['F'].items():
                agg['F'][k] += i
                agg['S'][k] += s
            for k, n in d['E'].items():
                agg['E'][k] += n
    seconds = sum(w['seconds'] for w in windows)
    for t, agg in threads.items():
        n = max(1, agg['samples'])
        print(f'\n=== {t}: {agg["samples"]} samples, cpu {agg["cpu"] / 1000:.1f} s in {seconds} s '
              f'({100 * agg["cpu"] / 1000 / max(1, seconds):.0f}% of a core), {agg["ivcsw"]} preemptions')
        print('  inclusive  self  function')
        for k, i in agg['F'].most_common(args.top):
            print(f'  {100 * i / n:8.1f}% {100 * agg["S"][k] / n:5.1f}%  {name(k)}')
        print('  -- by self')
        for k, s in agg['S'].most_common(args.top):
            if s == 0:
                break
            print(f'  {100 * agg["F"][k] / n:8.1f}% {100 * s / n:5.1f}%  {name(k)}')
        print('  -- edges (caller -> callee)')
        for (a, b), c in agg['E'].most_common(args.top):
            print(f'  {100 * c / n:8.1f}%  {name(a)} -> {name(b)}')
    print('\n=== process threads, last window')
    for line in windows[-1]['process'][:20]:
        print('  ' + line)


if __name__ == '__main__':
    main()
