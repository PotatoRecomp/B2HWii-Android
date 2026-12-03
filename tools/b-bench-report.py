#!/usr/bin/env python3
"""b-bench-report.py - Basara 2 Heroes benchmark report and A/B comparison (stdlib only).

    python -I tools/b-bench-report.py RUN [RUN ...] [--md OUT.md] [--busy-draws auto|N]
                                      [--cold 60] [--warm 240] [--timeline 30]

From SB3Utage's tools/u_bench_report.py, reading B2H's log lines. Protocol: tools/b-bench.md.

RUN is a folder written by tools/b-bench-record.sh (console.log, samples.tsv, meta.txt), a run folder
pulled by tools/b-bench.sh (its log/console.log is found), or a bare console.log (b-redmi-record.sh,
b-redmi-bench.sh). For every run: battle windows ("[vi] fps" lines with >= --busy-draws GX draws a frame)
against light ones, fps, game steps and frame times, game / GX / GPU / FrameWorker ms, the game thread's
CPU ms a frame (10 s summaries), clocks, temperatures and thermal status, cold (first --cold s of battle)
against warm (battle after --warm s of battle), and the cost per GX draw by draws-a-frame bucket. With two
or more runs: a side-by-side table with the deltas against the first run, and runs sharing a tag
(A/B/A/B) pooled per tag as well.

Facts about the log this relies on (each field is optional; a missing one shows as "-"):
  * runtime/src/hle/vi.cpp, with BASARA_LOG_FPS set (any value; the Beta sets it itself), every window
    of >= 2 s: "[vi] fps F: game G ms (gx, lock wait, N draws, copies, new copy textures), end_frame,
    pace, worst frame, jitter, K over 20 ms", then "[vi] game steps S a second (speed P%), K skipped
    draws", "[vi] idle", "[vi] audio mix", "[vi] render: worker", "[vi] gx thread" (GX Thread on only)
    and "[vi] system". "N draws" is GX draws a FRAME (draws / frames); the battle threshold is on it.
    "jitter" is the standard deviation of the window's frame times, "worst frame" its longest frame.
  * vi.cpp, always on: "[vi] summary 10 s: F fps shown, S steps/s (K skipped), frame, thread cpu C ms,
    K frames over 20 ms"; "thread cpu" is the game thread's CPU ms a frame.
  * aurora/lib/vulkan/vk_webgpu.cpp: "[vkgpu] gpu: M ms a frame (worst W), ..." every 2 s (on unless
    AURORA_VK_GPU_TIMING=0), from another thread: it goes with the next "[vi] fps" window.
  * runtime/src/main.cpp: "[runtime] pid=", "device:" (cpu max MHz per core), "settings:", "env.txt:"
    (debug.basara.env is not logged: the recorder puts it in meta.txt); host_suspend.cpp: "suspend:".
Frame-time percentiles are ESTIMATES: each window is rebuilt as worst frame + frames over 20 ms + the
rest, matching its mean, standard deviation and count over 20 ms. "% over 20 ms" and worst are exact.
The battle threshold: B2H's draws a frame in battle have not been measured yet, so by default ("auto")
it is half the 90th percentile of the draws of all the runs given (at least AUTO_FLOOR), the same for
every run of one report. Pass --busy-draws N once the first runs show where battle starts.
"""
import argparse
import math
import os
import re
import statistics as st
import sys

WINDOW_S = 2.0          # a "[vi] fps" line every 2 s of play (vi.cpp: window >= 2000 ms)
AUTO_FLOOR = 300        # auto threshold's minimum: well above the no-save dialog's 79 draws (b-bench.sh)
BUCKET_EDGES = (1.0, 1.5, 2.0, 3.0)   # battle cost buckets, in multiples of the battle threshold

RE_FPS = re.compile(r'\[vi\] fps ([\d.]+): game ([\d.]+) ms')
FPS_FIELDS = [(k, re.compile(p)) for k, p in (
    ('gx', r'\(gx ([\d.]+) ms'), ('lock', r'lock wait ([\d.]+) ms'), ('draws', r'([\d.]+) draws'),
    ('copies', r'([\d.]+) copies'), ('end_frame', r'end_frame ([\d.]+) ms'), ('pace', r'pace ([\d.]+) ms'),
    ('worst', r'worst frame ([\d.]+) ms'), ('jitter', r'jitter ([\d.]+) ms'), ('over', r'(\d+) over 20 ms'))]
RE_STEPS = re.compile(r'\[vi\] game steps ([\d.]+) a second \(speed ([\d.]+)%\), (\d+) skipped draws')
RE_IDLE = re.compile(r'\[vi\] idle ([\d.]+) ms a frame in ([\d.]+) waits')
RE_MIX = re.compile(r'\[vi\] audio mix: ([\d.]+) ms a frame')
RE_RENDER = re.compile(r'\[vi\] render: worker ([\d.]+) ms a cycle')
RE_WAITED = re.compile(r'game waited ([\d.]+) ms')
RE_GXT = re.compile(r'\[vi\] gx thread: busy ([\d.]+) ms')
RE_SYS = re.compile(r'\[vi\] system: game thread on cpu (-?\d+)')
SYS_FIELDS = [(k, re.compile(p)) for k, p in (
    ('proc', r'process cpu ([\d.]+)% of (\d+) cores'), ('clusters', r'clusters ([\d/]*) MHz'),
    ('cpu_c', r', cpu (-?[\d.]+) C'), ('gpu', r', gpu (-?\d+)% (-?\d+) MHz (-?[\d.]+) C'),
    ('ram', r'ram free ([\d.]+) GB'), ('batt_c', r'battery (-?[\d.]+) C'),
    ('thermal', r'thermal headroom (\S+) status (-?\d+)'))]
RE_GPU = re.compile(r'\[vkgpu\] gpu: ([\d.]+) ms a frame \(worst ([\d.]+)\)')
RE_GPU_HEAVY = re.compile(r'heaviest pass ([\d.]+) ms (\d+)x(\d+)')
RE_SUM = re.compile(r'\[vi\] summary (\d+) s: ([\d.]+) fps shown, (?:([\d.]+) steps/s \((\d+) skipped\), )?'
                    r'frame ([\d.]+) ms, thread cpu ([\d.]+) ms, (\d+) frames over 20 ms'
                    r'(?: \((\d+) s paused left out\))?')
RE_RESUMED = re.compile(r'\[runtime\] suspend: resumed after ([\d.]+) s')
RE_DEVMAX = re.compile(r'cpu max MHz ((?:\d+:\d+ ?)+)')
RE_VSYNC = re.compile(r'\[vi\] V-Sync: (.*)')


def pct(xs, p):
    """Linear-interpolated percentile (p in 0..1) of a list."""
    xs = sorted(xs)
    if not xs:
        return None
    k = (len(xs) - 1) * p
    lo = int(math.floor(k))
    hi = min(lo + 1, len(xs) - 1)
    return xs[lo] + (xs[hi] - xs[lo]) * (k - lo)


def wpct(pairs, p):
    """Percentile of (value, weight) pairs."""
    pairs = sorted((v, w) for v, w in pairs if w > 0)
    tot = sum(w for _, w in pairs)
    if not tot:
        return None
    acc = 0.0
    for v, w in pairs:
        acc += w
        if acc >= p * tot:
            return v
    return pairs[-1][0]


def mean(xs):
    xs = [x for x in xs if x is not None]
    return sum(xs) / len(xs) if xs else None


def fnum(v):
    try:
        f = float(v)
    except (TypeError, ValueError):
        return None
    return f if math.isfinite(f) else None


def fw_mean(ws, key):
    """Frame-weighted mean of a window field, over the windows that have it."""
    pairs = [(x[key], x['fps']) for x in ws if x.get(key) is not None]
    tot = sum(f for _, f in pairs)
    return sum(v * f for v, f in pairs) / tot if tot else None


def synth_frames(w):
    """Rebuilds a 2 s window's frames as (ms, count) pairs: the worst frame, the other frames over 20 ms
    at one value and the rest at another, solved so the count, mean and standard deviation match."""
    n = max(1, int(round(w['fps'] * WINDOW_S)))
    m = 1000.0 / w['fps']
    if w.get('worst') is None or w.get('jitter') is None or w.get('over') is None:
        return [(m, n)]
    s, worst, k = w['jitter'], max(w['worst'], m), min(w['over'], n)
    if n == 1:
        return [(m, 1)]
    s1 = n * m - worst
    s2 = n * (s * s + m * m) - worst * worst
    if k <= 1:
        b = s1 / (n - 1)
        if k == 0:
            b = min(b, 20.0)
        return [(worst, 1), (max(b, 1.0), n - 1)]
    p, q = k - 1, n - k
    if q == 0:
        return [(worst, 1), (s1 / p, p)]
    disc = p * p * s1 * s1 - p * (p + q) * (s1 * s1 - q * s2)
    a = (p * s1 + math.sqrt(max(0.0, disc))) / (p * (p + q))
    a = min(max(a, 20.01), max(worst, 20.01))
    b = min(max((s1 - p * a) / q, 1.0), 20.0)
    return [(worst, 1), (a, p), (b, q)]


# --------------------------------------------------------------------------------------------------
# loading
# --------------------------------------------------------------------------------------------------
def read_meta(path):
    meta = {}
    if os.path.isfile(path):
        for line in open(path, encoding='utf-8', errors='replace'):
            if '=' in line:
                k, v = line.rstrip('\r\n').split('=', 1)
                meta[k.strip()] = v.strip()
    return meta


def parse_sys(line):
    sysd = {'core': int(RE_SYS.search(line).group(1)), 'proc': None, 'cores': None, 'clusters': [],
            'cpu_c': None, 'gpu_busy': None, 'gpu_mhz': None, 'gpu_c': None, 'ram': None, 'batt_c': None,
            'headroom': None, 'status': None, 'hot': line.rstrip().endswith('(hot)')}
    for k, rx in SYS_FIELDS:
        m = rx.search(line)
        if not m:
            continue
        g = m.groups()
        if k == 'proc':
            sysd['proc'], sysd['cores'] = fnum(g[0]), int(g[1])
        elif k == 'clusters':
            sysd['clusters'] = [int(x) for x in g[0].split('/') if x]
        elif k == 'gpu':
            sysd['gpu_busy'], sysd['gpu_mhz'], sysd['gpu_c'] = int(g[0]), int(g[1]), fnum(g[2])
        elif k == 'thermal':
            sysd['headroom'], sysd['status'] = fnum(g[0]), int(g[1])
        else:
            sysd[k] = fnum(g[0])
    # -1 = not readable on this phone (system_stats.h)
    for k in ('cpu_c', 'gpu_c', 'batt_c', 'gpu_busy', 'gpu_mhz', 'headroom'):
        if sysd[k] is not None and sysd[k] < 0:
            sysd[k] = None
    return sysd


def parse_log(path):
    info = {'device': '', 'settings': '', 'version': '', 'vsync': '', 'env': [], 'boost': [], 'thermal': [],
            'suspends': 0, 'paused_s': 0.0, 'pid': '', 'beta_fps': False, 'gpu_implausible': False}
    wins, sums = [], []
    cur = None
    pending_gpu = None
    pause_flag = False
    pause_s = 0.0
    seen_boost = set()
    for raw in open(path, encoding='utf-8', errors='replace'):
        line = raw.rstrip('\r\n')
        if not line:
            continue
        if line.startswith('[vkgpu] '):
            m = RE_GPU.search(line)
            if m:
                pending_gpu = {'ms': float(m.group(1)), 'worst': float(m.group(2))}
                mm = RE_GPU_HEAVY.search(line)
                if mm:
                    pending_gpu['heavy_ms'] = float(mm.group(1))
                    pending_gpu['res'] = mm.group(2) + 'x' + mm.group(3)
            elif 'gpu timestamps add up to' in line:
                info['gpu_implausible'] = True
            continue
        if line.startswith('[vi] '):
            m = RE_FPS.search(line)
            if m:
                cur = {'fps': float(m.group(1)), 'game': float(m.group(2)), 'gpu': pending_gpu, 'sys': None,
                       'steps': None, 'speed': None, 'skipped': None, 'idle': None, 'mix': None,
                       'render': None, 'render_wait': None, 'gxt': None, 'gxt_wait': None,
                       'paused': pause_flag, 'pause_s': pause_s}
                for k, rx in FPS_FIELDS:
                    mm = rx.search(line)
                    cur[k] = (int(mm.group(1)) if k == 'over' else float(mm.group(1))) if mm else None
                wins.append(cur)
                pending_gpu, pause_flag, pause_s = None, False, 0.0
                continue
            m = RE_SUM.search(line)
            if m:
                g = m.groups()
                sums.append({'span': int(g[0]), 'fps': float(g[1]), 'steps': fnum(g[2]),
                             'skipped': int(g[3]) if g[3] else None, 'frame': float(g[4]), 'cpu': float(g[5]),
                             'over': int(g[6]), 'paused': int(g[7] or 0), 'end': len(wins)})
                continue
            if cur is None:
                if not info['vsync']:
                    m = RE_VSYNC.search(line)
                    if m:
                        info['vsync'] = m.group(1)
                continue
            m = RE_STEPS.search(line)
            if m:
                if cur['steps'] is None:
                    cur['steps'], cur['speed'], cur['skipped'] = float(m.group(1)), float(m.group(2)), int(m.group(3))
                continue
            m = RE_IDLE.search(line)
            if m:
                if cur['idle'] is None:
                    cur['idle'] = float(m.group(1))
                continue
            m = RE_MIX.search(line)
            if m:
                if cur['mix'] is None:
                    cur['mix'] = float(m.group(1))
                continue
            m = RE_RENDER.search(line)
            if m:
                if cur['render'] is None:
                    cur['render'] = float(m.group(1))
                    mm = RE_WAITED.search(line)
                    cur['render_wait'] = float(mm.group(1)) if mm else None
                continue
            m = RE_GXT.search(line)
            if m:
                if cur['gxt'] is None:
                    cur['gxt'] = float(m.group(1))
                    mm = RE_WAITED.search(line)
                    cur['gxt_wait'] = float(mm.group(1)) if mm else None
                continue
            if RE_SYS.search(line):
                if cur['sys'] is None:
                    cur['sys'] = parse_sys(line)
                continue
            continue
        if not line.startswith('[runtime] '):
            continue
        if '] suspend: game paused' in line:
            info['suspends'] += 1
            pause_flag = True
        m = RE_RESUMED.search(line)
        if m:
            pause_s += float(m.group(1))
            info['paused_s'] += float(m.group(1))
            pause_flag = True
        if '] device: ' in line and not info['device']:
            info['device'] = line.split('] device: ', 1)[1]
            mm = RE_DEVMAX.search(line)
            if mm:
                info['core_max'] = {int(a): int(b) for a, b in (x.split(':') for x in mm.group(1).split())}
        elif '] settings: ' in line and not info['settings']:
            info['settings'] = line.split('] settings: ', 1)[1]
        elif '] env.txt: ' in line:
            info['env'].append(line.split('] env.txt: ', 1)[1])
        elif line.startswith('[runtime] pid=') and not info['pid']:
            info['pid'] = line.split('=', 1)[1]
        elif line.startswith('[runtime] WiiCompiled ') and not info['version']:
            info['version'] = line[len('[runtime] WiiCompiled '):]
        elif '] beta build: frame timing log on' in line:
            info['beta_fps'] = True
        elif '] cpu boost: ' in line:
            text = line.split('] cpu boost: ', 1)[1]
            key = re.sub(r'\d+', 'N', text)
            if key not in seen_boost and len(info['boost']) < 8:
                seen_boost.add(key)
                info['boost'].append(text)
        elif '] thermal' in line and len(info['thermal']) < 4:
            info['thermal'].append(line.split('] ', 1)[1].replace('thermal: ', '', 1))
    # elapsed seconds at each window's end
    t = 0.0
    for w in wins:
        t += WINDOW_S + w['pause_s']
        w['t'] = t
        w['valid'] = (not w['paused']) and w['fps'] >= 1.0
    # "resumed after N s" is missing when the game was closed while paused: the summaries know (if any)
    info['paused_s'] = max(info['paused_s'], float(sum(s['paused'] for s in sums)))
    return info, wins, sums


def read_tsv(path):
    rows = []
    if not os.path.isfile(path):
        return rows
    with open(path, encoding='utf-8', errors='replace') as f:
        head = f.readline().rstrip('\r\n').split('\t')
        for line in f:
            parts = line.rstrip('\r\n').split('\t')
            if len(parts) < len(head):
                parts += [''] * (len(head) - len(parts))
            rows.append(dict(zip(head, parts)))
    for r in rows:
        r['_el'] = fnum(r.get('el_s')) or 0.0
    return rows


def find_log(path):
    """console.log in the folder, or below it (b-bench.sh pulls <run>/log/console.log), or any *.log."""
    top = os.path.join(path, 'console.log')
    if os.path.isfile(top):
        return top
    base = path.rstrip('/\\').count(os.sep)
    for root, dirs, files in os.walk(path):
        dirs.sort()
        if 'console.log' in files:
            return os.path.join(root, 'console.log')
        if root.count(os.sep) - base >= 3:
            dirs[:] = []
    cands = sorted(f for f in os.listdir(path) if f.endswith('.log'))
    return os.path.join(path, cands[0]) if cands else None


def load_run(path):
    path = os.path.normpath(path)
    if os.path.isdir(path):
        log = find_log(path)
        meta = read_meta(os.path.join(path, 'meta.txt'))
        rows = read_tsv(os.path.join(path, 'samples.tsv'))
        tag = meta.get('tag') or os.path.basename(path)
        label = os.path.basename(path)
        outdir = path
    else:
        log, meta, rows = path, {}, []
        tag = label = os.path.splitext(os.path.basename(path))[0]
        outdir = os.path.dirname(path) or '.'
    run = {'path': path, 'label': label, 'tag': tag, 'meta': meta, 'rows': rows, 'outdir': outdir,
           'log': log, 'info': {}, 'wins': [], 'sums': []}
    if log and os.path.isfile(log):
        run['info'], run['wins'], run['sums'] = parse_log(log)
    env = os.path.join(outdir, 'env.txt') if os.path.isdir(path) else ''
    if not run['info'].get('env') and env and os.path.isfile(env):   # no log: the env.txt pulled with it
        run['info'].setdefault('env', [])
        run['info']['env'] = [l.strip() for l in open(env, encoding='utf-8', errors='replace')
                              if l.strip() and not l.lstrip().startswith('#')]
    return run


# --------------------------------------------------------------------------------------------------
# battle threshold and classification
# --------------------------------------------------------------------------------------------------
def busy_threshold(runs):
    """(threshold, how it was chosen): --busy-draws N, or auto over every run of the report."""
    if ARGS.busy_draws != 'auto':
        return int(ARGS.busy_draws), 'set with --busy-draws'
    d = [w['draws'] for r in runs for w in r['wins'] if w['valid'] and w['draws'] is not None]
    src = 'log windows'
    if not d:
        d = [fnum(x.get('vi_draws')) for r in runs for x in r['rows'] if x.get('pid')]
        d = [v for v in d if v is not None]
        src = 'sampler rows'
    if not d:
        return AUTO_FLOOR, 'auto, no draws in any run: %d' % AUTO_FLOOR
    top = pct(d, 0.9)
    thr = max(AUTO_FLOOR, int(round(top * 0.5 / 100.0)) * 100)
    return thr, 'auto: half the 90th percentile (%.0f) of all runs\' %s, at least %d; fix it with ' \
                '--busy-draws N' % (top, src, AUTO_FLOOR)


def classify(run):
    """Marks battle windows, summaries and sampler rows against BUSY, with battle seconds so far."""
    busy_t = 0.0
    for w in run['wins']:
        w['busy'] = w['valid'] and w['draws'] is not None and w['draws'] >= BUSY
        if w['busy']:
            busy_t += WINDOW_S
        w['busy_t'] = busy_t
    # each summary covers the windows since the one before it
    prev, wins = 0, run['wins']
    for s in run['sums']:
        cov = [w for w in wins[prev:s['end']] if w['valid']]
        s['busy_frac'] = (sum(1 for w in cov if w['busy']) / len(cov)) if cov else 0.0
        s['busy_t'] = wins[s['end'] - 1]['busy_t'] if s['end'] else 0.0
        s['t'] = wins[s['end'] - 1]['t'] if s['end'] else 0.0
        prev = s['end']
    # sampler rows: busy = newest fps line >= BUSY while the game runs
    busy_t, prev_el = 0.0, None
    for r in run['rows']:
        el = r['_el']
        dt = min(3.0, el - prev_el) if prev_el is not None else 0.0
        prev_el = el
        d = fnum(r.get('vi_draws'))
        r['_busy'] = bool(r.get('pid')) and d is not None and d >= BUSY
        if r['_busy']:
            busy_t += dt
        r['_busy_t'] = busy_t


# --------------------------------------------------------------------------------------------------
# segments and metrics
# --------------------------------------------------------------------------------------------------
SEGS = ('battle', 'cold', 'warm', 'light')


def segment(run):
    w = run['wins']
    segw = {'battle': [x for x in w if x['busy']],
            'cold': [x for x in w if x['busy'] and x['busy_t'] <= ARGS.cold],
            'warm': [x for x in w if x['busy'] and x['busy_t'] > ARGS.warm],
            'light': [x for x in w if x['valid'] and not x['busy']]}
    s = run['sums']
    segs = {'battle': [x for x in s if x['busy_frac'] >= 0.6],
            'cold': [x for x in s if x['busy_frac'] >= 0.6 and x['busy_t'] <= ARGS.cold],
            'warm': [x for x in s if x['busy_frac'] >= 0.6 and x['busy_t'] > ARGS.warm],
            'light': [x for x in s if x['busy_frac'] <= 0.4]}
    r = [x for x in run['rows'] if x.get('pid')]
    segr = {'battle': [x for x in r if x['_busy']],
            'cold': [x for x in r if x['_busy'] and x['_busy_t'] <= ARGS.cold],
            'warm': [x for x in r if x['_busy'] and x['_busy_t'] > ARGS.warm],
            'light': [x for x in r if not x['_busy']]}
    return segw, segs, segr


def fast_cores(info):
    cm = info.get('core_max')
    if cm:
        top = max(cm.values())
        return {c for c, v in cm.items() if v == top}
    return None


def policies_of(rows):
    if not rows:
        return []
    return sorted(int(k[1:-4]) for k in rows[0] if re.fullmatch(r'f\d+_cur', k))


def metrics(ws, ss, rs, info):
    """One segment's numbers: ws = windows, ss = summaries, rs = sampler rows."""
    out = {}
    if ws:
        frames = [x['fps'] * WINDOW_S for x in ws]
        nf = sum(frames)
        out['seconds'] = len(ws) * WINDOW_S
        out['fps'] = nf / (len(ws) * WINDOW_S)
        out['fps_med'] = pct([x['fps'] for x in ws], 0.5)
        out['fps_p10'] = pct([x['fps'] for x in ws], 0.1)
        out['fps_min'] = min(x['fps'] for x in ws)
        out['steps'] = mean([x['steps'] for x in ws])
        out['speed'] = mean([x['speed'] for x in ws])
        sk = [x['skipped'] for x in ws if x['skipped'] is not None]
        out['skipped'] = sum(sk) / (len(sk) * WINDOW_S) if sk else None
        out['ft_mean'] = 1000.0 / out['fps']
        pairs = [pv for x in ws for pv in synth_frames(x)]
        out['ft_p50'] = wpct(pairs, 0.50)
        out['ft_p90'] = wpct(pairs, 0.90)
        out['ft_p99'] = wpct(pairs, 0.99)
        ov = [(x['over'], f) for x, f in zip(ws, frames) if x['over'] is not None]
        out['over20'] = 100.0 * sum(o for o, _ in ov) / sum(f for _, f in ov) if ov else None
        wo = [x['worst'] for x in ws if x['worst'] is not None]
        out['worst_med'] = pct(wo, 0.5)
        out['worst_max'] = max(wo) if wo else None
        for k in ('game', 'gx', 'lock', 'idle', 'mix', 'render_wait', 'gxt', 'gxt_wait'):
            out[k] = fw_mean(ws, k)
        out['game_med'] = pct([x['game'] for x in ws], 0.5)
        dw = [(x['draws'], x['game'], f) for x, f in zip(ws, frames) if x['draws'] is not None]
        out['draws'] = pct([d for d, _, _ in dw], 0.5)
        dr = sum(d * f for d, _, f in dw)
        out['us_draw'] = 1000.0 * sum(g * f for _, g, f in dw) / dr if dr else None
        g = [x['gpu']['ms'] for x in ws if x['gpu']]
        out['gpu'] = mean(g)
        out['gpu_p90'] = pct(g, 0.9)
        out['render'] = mean([x['render'] for x in ws])
        sy = [x['sys'] for x in ws if x['sys']]
        if sy:
            cl = [s['clusters'] for s in sy if s['clusters']]
            if cl:
                out['clusters'] = [mean([c[i] for c in cl if len(c) > i]) for i in range(max(len(c) for c in cl))]
            cc = [s['cpu_c'] for s in sy if s['cpu_c'] is not None]
            out['cpu_c'] = mean(cc)
            out['cpu_c_max'] = max(cc) if cc else None
            out['gpu_c'] = mean([s['gpu_c'] for s in sy])
            out['gpu_busy'] = mean([s['gpu_busy'] for s in sy])
            out['gpu_mhz'] = mean([s['gpu_mhz'] for s in sy])
            bc = [s['batt_c'] for s in sy if s['batt_c'] is not None]
            if bc:
                out['batt_c_start'], out['batt_c_end'], out['batt_c_max'] = bc[0], bc[-1], max(bc)
            ts = [s['status'] for s in sy if s['status'] is not None]
            out['tstatus'] = max(ts) if ts else None
            hr = [s['headroom'] for s in sy if s['headroom'] is not None]
            out['headroom_max'] = max(hr) if hr else None
            out['hot'] = 100.0 * sum(1 for s in sy if s['hot']) / len(sy)
            out['proc'] = mean([s['proc'] for s in sy])
            fc = fast_cores(info)
            if fc:
                out['on_fast'] = 100.0 * sum(1 for s in sy if s['core'] in fc) / len(sy)
    if ss:
        out['tcpu'] = mean([x['cpu'] for x in ss])
        out['tcpu_med'] = pct([x['cpu'] for x in ss], 0.5)
        out['sum_fps'] = mean([x['fps'] for x in ss])
        out['sum_steps'] = mean([x['steps'] for x in ss])
        out['sum_n'] = len(ss)
    if rs:
        pols = policies_of(rs)
        if pols:
            hw = {p: max((fnum(r.get('f%d_hw' % p)) or 0) for r in rs) for p in pols}
            big = max(pols, key=lambda p: (hw[p], p))
            little = min(pols, key=lambda p: (hw[p], p))
            cur = [fnum(r.get('f%d_cur' % big)) for r in rs]
            mxv = [fnum(r.get('f%d_max' % big)) for r in rs]
            out['s_big'] = mean(cur)
            out['s_big_p90'] = pct([c for c in cur if c is not None], 0.9)
            out['s_big_max'] = mean(mxv)
            out['s_big_hw'] = hw[big]
            capped = [m for m in mxv if m is not None]
            out['s_capped'] = 100.0 * sum(1 for m in capped if m < hw[big]) / len(capped) if capped else None
            if little != big:
                out['s_little'] = mean([fnum(r.get('f%d_cur' % little)) for r in rs])
                out['s_little_max'] = mean([fnum(r.get('f%d_max' % little)) for r in rs])
            big_cpus = set(range(big, (min([p for p in pols if p > big], default=big + 64))))
            gc = [int(r['game_core']) for r in rs if r.get('game_core', '').lstrip('-').isdigit()]
            if gc:
                out['s_game_on_big'] = 100.0 * sum(1 for c in gc if c in big_cpus) / len(gc)
        for k in ('game', 'gx', 'fw', 'proc'):
            out['s_%s_pct' % k] = mean([fnum(r.get('%s_pct' % k)) for r in rs])
        for k in ('cpu_c', 'gpu_c', 'skin_c', 'batt_zone_c', 'batt_c'):
            v = [fnum(r.get(k)) for r in rs]
            v = [x for x in v if x is not None]
            if v:
                out['s_' + k] = mean(v)
                out['s_%s_max' % k] = max(v)
                out['s_%s_start' % k] = v[0]
                out['s_%s_end' % k] = v[-1]
        ts = [int(r['thermal_status']) for r in rs if r.get('thermal_status', '').lstrip('-').isdigit()]
        out['s_tstatus'] = max(ts) if ts else None
        cc = [fnum(r.get('cool_cpu')) for r in rs]
        cc = [x for x in cc if x is not None]
        out['s_cool_cpu'] = max(cc) if cc else None
        pl = [r.get('plugged') for r in rs if r.get('plugged')]
        out['s_plugged'] = '%s->%s' % (pl[0], pl[-1]) if pl else None
    return out


def run_extras(run):
    """Run-wide facts for the header and the comparability check."""
    info, rows, wins = run['info'], run['rows'], run['wins']
    ex = {}
    bc = [w['sys']['batt_c'] for w in wins if w['sys'] and w['sys']['batt_c'] is not None]
    ex['batt_start'] = bc[0] if bc else None
    if rows:
        bt = [fnum(r.get('batt_c')) for r in rows if fnum(r.get('batt_c')) is not None]
        if bt:
            ex['batt_start'] = bt[0]
        pl = [r.get('plugged') for r in rows if r.get('plugged')]
        ex['plugged'] = pl[0] if pl else None
        bs = [r.get('batt_status') for r in rows if r.get('batt_status')]
        ex['batt_status'] = bs[0] if bs else None
    return ex


def app_build(meta):
    """The installed app as the recorder saw it: version, versionCode, install/update time."""
    if not meta.get('app_version') and not meta.get('app_version_code'):
        return ''
    return '%s %s (%s, installed %s)' % (meta.get('app', ''), meta.get('app_version', '?'),
                                         meta.get('app_version_code', '?'), meta.get('app_installed', '?'))


# --------------------------------------------------------------------------------------------------
# rendering: blocks of headings, text and tables, written as plain text and as Markdown
# --------------------------------------------------------------------------------------------------
class Table:
    def __init__(self, head, rows, title=None):
        self.head, self.rows, self.title = head, rows, title

    def text(self):
        cols = list(zip(*([self.head] + self.rows))) if self.rows else [[h] for h in self.head]
        wid = [max(len(str(c)) for c in col) for col in cols]
        fmt = lambda r: '  '.join((str(c).ljust(wid[0]) if i == 0 else str(c).rjust(wid[i])) for i, c in enumerate(r))
        lines = ([self.title] if self.title else []) + [fmt(self.head), '  '.join('-' * x for x in wid)]
        return '\n'.join(lines + [fmt(r) for r in self.rows])

    def md(self):
        esc = lambda c: str(c).replace('|', '\\|')
        lines = (['**%s**' % self.title, ''] if self.title else [])
        lines.append('| ' + ' | '.join(esc(h) for h in self.head) + ' |')
        lines.append('|' + '|'.join(':---' if i == 0 else '---:' for i in range(len(self.head))) + '|')
        lines += ['| ' + ' | '.join(esc(c) for c in r) + ' |' for r in self.rows]
        return '\n'.join(lines)


def fmt(v, spec):
    if v is None or v == '':
        return '-'
    if isinstance(v, list):
        return '/'.join(fmt(x, spec) for x in v) if v else '-'
    if isinstance(v, str):
        return v
    if spec == 'd':
        return '%d' % v
    return format(v, spec)


def kd(v):
    return ('%.1fk' % (v / 1000.0)).replace('.0k', 'k') if v >= 1000 else '%d' % v


# metric key, label, format, better ('hi' / 'lo' / None)
SEG_ROWS = [
    ('seconds', 'seconds', '.0f', None),
    ('fps', 'fps (frames / time)', '.1f', 'hi'),
    ('fps_med', 'fps median of 2 s windows', '.1f', 'hi'),
    ('fps_p10', 'fps p10 of 2 s windows', '.1f', 'hi'),
    ('steps', 'game steps a second', '.1f', 'hi'),
    ('speed', 'game speed % of 60 steps', '.0f', 'hi'),
    ('skipped', 'skipped draws a second', '.1f', None),
    ('ft_mean', 'frame ms mean', '.2f', 'lo'),
    ('ft_p50', 'frame ms p50 (est.)', '.1f', 'lo'),
    ('ft_p90', 'frame ms p90 (est.)', '.1f', 'lo'),
    ('ft_p99', 'frame ms p99 (est.)', '.1f', 'lo'),
    ('over20', '% frames over 20 ms', '.1f', 'lo'),
    ('worst_med', 'worst frame ms, median', '.1f', 'lo'),
    ('worst_max', 'worst frame ms, max', '.1f', 'lo'),
    ('game', 'game ms a frame', '.2f', 'lo'),
    ('gx', 'gx ms a frame (game thread)', '.2f', 'lo'),
    ('lock', 'gx lock wait ms a frame', '.2f', 'lo'),
    ('tcpu', 'game thread cpu ms a frame', '.1f', 'lo'),
    ('idle', 'scheduler idle ms a frame', '.2f', None),
    ('draws', 'GX draws a frame, median', '.0f', None),
    ('us_draw', 'game us per GX draw', '.3f', 'lo'),
    ('gpu', 'gpu ms a frame', '.2f', 'lo'),
    ('gpu_p90', 'gpu ms p90', '.2f', 'lo'),
    ('render', 'FrameWorker ms a cycle', '.2f', 'lo'),
    ('render_wait', 'game waited for FrameWorker ms', '.2f', 'lo'),
    ('gxt', 'GxThread busy ms a frame', '.2f', 'lo'),
    ('gxt_wait', 'game waited for GxThread ms', '.2f', 'lo'),
    ('mix', 'audio mix ms a frame', '.2f', 'lo'),
    ('clusters', 'clusters MHz (log, mean)', '.0f', 'hi'),
    ('on_fast', '% windows game thread on fastest cores', '.0f', 'hi'),
    ('proc', 'process cpu % of all cores', '.0f', None),
    ('gpu_busy', 'gpu busy % (log)', '.0f', None),
    ('gpu_mhz', 'gpu MHz (log)', '.0f', None),
    ('cpu_c', 'cpu C mean (log)', '.1f', 'lo'),
    ('cpu_c_max', 'cpu C max (log)', '.0f', 'lo'),
    ('gpu_c', 'gpu C mean (log)', '.1f', 'lo'),
    ('batt_c_start', 'battery C first (log)', '.0f', None),
    ('batt_c_end', 'battery C last (log)', '.0f', None),
    ('tstatus', 'thermal status max (log)', 'd', 'lo'),
    ('headroom_max', 'thermal headroom max (log)', '.2f', 'lo'),
    ('hot', '% windows thermal control hot', '.0f', 'lo'),
    ('s_big', 'big cluster cur MHz (sampler)', '.0f', 'hi'),
    ('s_big_p90', 'big cluster cur MHz p90 (sampler)', '.0f', 'hi'),
    ('s_big_max', 'big cluster scaling_max MHz', '.0f', 'hi'),
    ('s_big_hw', 'big cluster cpuinfo_max MHz', '.0f', None),
    ('s_capped', '% samples big max below hw max', '.0f', 'lo'),
    ('s_little', 'little cluster cur MHz', '.0f', None),
    ('s_game_pct', 'game thread cpu % (sampler)', '.0f', None),
    ('s_game_on_big', '% samples game thread on big', '.0f', 'hi'),
    ('s_gx_pct', 'GxThread cpu %', '.0f', None),
    ('s_fw_pct', 'FrameWorker cpu %', '.0f', None),
    ('s_proc_pct', 'process cpu % (of one core)', '.0f', None),
    ('s_cpu_c', 'cpu zone C mean (sampler)', '.1f', 'lo'),
    ('s_cpu_c_max', 'cpu zone C max (sampler)', '.1f', 'lo'),
    ('s_skin_c', 'skin zone C mean', '.1f', 'lo'),
    ('s_batt_c_start', 'battery C start (dumpsys)', '.1f', None),
    ('s_batt_c_end', 'battery C end (dumpsys)', '.1f', None),
    ('s_tstatus', 'thermal status max (dumpsys)', 'd', 'lo'),
    ('s_cool_cpu', 'cpu cooling device max', 'g', 'lo'),
    ('s_plugged', 'power source start->end', 's', None),
]
# rows of the comparison table: (segment, metric key)
CMP_ROWS = [('battle', k) for k in ('seconds', 'fps', 'fps_med', 'fps_p10', 'steps', 'speed', 'ft_p50', 'ft_p90',
                                     'ft_p99', 'over20', 'worst_med', 'game', 'gx', 'tcpu', 'idle', 'draws',
                                     'us_draw', 'gpu', 'render', 'render_wait', 'gxt', 'gxt_wait', 'clusters',
                                     'on_fast', 'gpu_busy', 'cpu_c', 'cpu_c_max', 'batt_c_end', 'tstatus', 'hot',
                                     's_big', 's_big_max', 's_capped', 's_game_pct', 's_game_on_big', 's_gx_pct',
                                     's_fw_pct', 's_cpu_c_max', 's_skin_c', 's_batt_c_end', 's_tstatus',
                                     's_plugged')] + \
           [('cold', k) for k in ('seconds', 'fps', 'ft_p99', 'game', 'tcpu', 'us_draw', 'clusters', 's_big', 'cpu_c')] + \
           [('warm', k) for k in ('seconds', 'fps', 'ft_p99', 'game', 'tcpu', 'us_draw', 'clusters', 's_big', 'cpu_c')] + \
           [('light', k) for k in ('seconds', 'fps', 'game', 'tcpu')]
ROWDEF = {k: (lab, f, b) for k, lab, f, b in SEG_ROWS}


def scalar(v):
    if isinstance(v, list):
        return v[-1] if v else None       # the last cluster: the big one in SampleSystemStats' order
    return v


def delta_text(a, b, spec, better):
    a, b = scalar(a), scalar(b)
    if not isinstance(a, (int, float)) or not isinstance(b, (int, float)):
        return '-'
    d = b - a
    s = format(d, '+' + (spec if spec not in ('d', 's', 'g') else '.0f'))
    if a:
        s += ' (%+.1f%%)' % (100.0 * d / abs(a))
    if better and a and abs(d / a) >= 0.02:
        s += ' better' if (d > 0) == (better == 'hi') else ' worse'
    return s


def run_section(run, blocks):
    info, meta = run['info'], run['meta']
    blocks.append(('h2', run['label']))
    lines = ['log: %s' % (run['log'] or '(none)')]
    if run['rows']:
        lines.append('samples: %d rows, %s' % (len(run['rows']), meta.get('stop', '')))
    if meta:
        lines.append('recorded: %s .. %s, %s, %s' % (meta.get('start', '?'), meta.get('end', '?'),
                                                  meta.get('model', ''), meta.get('transport', '')))
    if app_build(meta):
        lines.append('app: ' + app_build(meta))
    if info.get('version'):
        lines.append('runtime: WiiCompiled ' + info['version'])
    if info.get('device'):
        lines.append('device: ' + info['device'])
    if info.get('vsync'):
        lines.append('V-Sync: ' + info['vsync'])
    if info.get('settings'):
        lines.append('settings: ' + info['settings'])
    lines.append('env.txt: ' + (', '.join(info.get('env', [])) or '(nothing)'))
    if meta.get('debug_basara_env'):
        lines.append('debug.basara.env: ' + meta['debug_basara_env'])
    if info.get('beta_fps'):
        lines.append('BASARA_LOG_FPS: on by itself (Beta build)')
    if info.get('boost'):
        lines.append('cpu boost: ' + ' | '.join(info['boost']))
    if info.get('thermal'):
        lines.append('thermal: ' + ' | '.join(info['thermal']))
    if info.get('gpu_implausible'):
        lines.append('gpu: the driver\'s timestamps added up to more than the wall time; gpu ms is not reliable')
    w = run['wins']
    if w:
        nb = sum(1 for x in w if x['busy'])
        lines.append('log windows: %d x %.0f s (%.0f s), battle %d (%.0f s), light %d, left out %d '
                     '(%d pauses, %.0f s paused)' % (len(w), WINDOW_S, w[-1]['t'], nb, nb * WINDOW_S,
                                                     sum(1 for x in w if x['valid'] and not x['busy']),
                                                     sum(1 for x in w if not x['valid']), info['suspends'],
                                                     info['paused_s']))
        d = [x['draws'] for x in w if x['valid'] and x['draws'] is not None]
        if d:
            lines.append('GX draws a frame (valid windows): p10 %.0f, p50 %.0f, p90 %.0f, max %.0f; battle >= %d'
                         % (pct(d, 0.1), pct(d, 0.5), pct(d, 0.9), max(d), BUSY))
    elif not run['log'] or not os.path.isfile(run['log']):
        lines.append('no console.log (the recorder saw no game): sampler data only')
    else:
        lines.append('no "[vi] fps" lines: was BASARA_LOG_FPS set (env.txt, debug.basara.env or the Beta)?')
    blocks.append(('p', '\n'.join(lines)))
    segw, segs, segr = segment(run)
    ms = {s: metrics(segw[s], segs[s], segr[s], info) for s in SEGS}
    run['metrics'] = ms
    rows = []
    for k, lab, f, _ in SEG_ROWS:
        vals = [ms[s].get(k) for s in SEGS]
        if all(v is None for v in vals):
            continue
        rows.append([lab] + [fmt(v, f) for v in vals])
    head = ['', 'battle', 'cold <=%ds' % ARGS.cold, 'warm >%ds' % ARGS.warm, 'light']
    if rows:
        blocks.append(('table', Table(head, rows, 'segments (battle = >= %d GX draws a frame; cold/warm by seconds '
                                              'of battle so far)' % BUSY)))
    # cost by draws-a-frame bucket (battle windows), in multiples of the threshold
    brow = []
    edges = [int(BUSY * e) for e in BUCKET_EDGES] + [10 ** 9]
    for lo, hi in zip(edges, edges[1:]):
        b = [x for x in segw['battle'] if lo <= x['draws'] < hi]
        if not b:
            continue
        m = metrics(b, [], [], info)
        brow.append(['%s-%s' % (kd(lo), kd(hi) if hi < 10 ** 9 else 'up'),
                     fmt(m['seconds'], '.0f'), fmt(m['fps'], '.1f'), fmt(m['game'], '.2f'),
                     fmt(m['us_draw'], '.3f'), fmt(m.get('gpu'), '.2f'), fmt(m['ft_p99'], '.1f'),
                     fmt(m.get('clusters'), '.0f')])
    if brow:
        blocks.append(('table', Table(['GX draws a frame', 's', 'fps', 'game ms', 'us/draw', 'gpu ms', 'p99 ms',
                                       'clusters MHz'], brow, 'battle cost by draws a frame')))
    # timeline from the log
    step = max(1, int(round(ARGS.timeline / WINDOW_S)))
    trow = []
    valid = [x for x in w if x['valid']]
    for i in range(0, len(valid), step):
        c = valid[i:i + step]
        sy = [x['sys'] for x in c if x['sys']]
        g = [x['gpu']['ms'] for x in c if x['gpu']]
        cl = [s['clusters'] for s in sy if s['clusters']]
        dr = [x['draws'] for x in c if x['draws'] is not None]
        ov = [(x['over'], x['fps'] * WINDOW_S) for x in c if x['over'] is not None]
        bc = [s['batt_c'] for s in sy if s['batt_c'] is not None]
        ts = [s['status'] for s in sy if s['status'] is not None]
        trow.append(['%.0f' % c[-1]['t'], '%.0f' % c[-1]['busy_t'],
                     '%.1f' % (sum(x['fps'] for x in c) / len(c)), fmt(mean([x['speed'] for x in c]), '.0f'),
                     fmt(pct(dr, 0.5), '.0f'), '%.1f' % mean([x['game'] for x in c]), fmt(mean(g), '.1f'),
                     fmt(100.0 * sum(o for o, _ in ov) / max(1.0, sum(f for _, f in ov)) if ov else None, '.0f'),
                     fmt([mean([s[j] for s in cl if len(s) > j]) for j in range(max((len(s) for s in cl), default=0))],
                         '.0f'),
                     fmt(mean([s['cpu_c'] for s in sy]), '.0f'), fmt(bc[-1] if bc else None, '.0f'),
                     fmt(max(ts) if ts else None, 'd')])
    if trow:
        blocks.append(('table', Table(['t s', 'battle s', 'fps', 'speed %', 'draws', 'game ms', 'gpu ms', '%>20ms',
                                       'clusters MHz', 'cpu C', 'batt C', 'thermal'], trow,
                                      'log timeline (every %d s of play)' % (step * WINDOW_S))))
    # timeline from the sampler
    rs = [r for r in run['rows']]
    if rs:
        pols = policies_of(rs)
        hw = {p: max((fnum(r.get('f%d_hw' % p)) or 0) for r in rs) for p in pols}
        order = sorted(pols, key=lambda p: (-hw[p], -p))
        srow, t0 = [], rs[0]['_el']
        bucket, nxt = [], t0 + ARGS.timeline
        for r in rs + [None]:
            if r is not None and r['_el'] < nxt:
                bucket.append(r)
                continue
            if bucket:
                cl = ' '.join('%s/%s' % (fmt(mean([fnum(x.get('f%d_cur' % p)) for x in bucket]), '.0f'),
                                         fmt(mean([fnum(x.get('f%d_max' % p)) for x in bucket]), '.0f'))
                              for p in order)
                cores = [x.get('game_core') for x in bucket if x.get('game_core')]
                srow.append(['%.0f' % bucket[-1]['_el'], '%.0f' % bucket[-1]['_busy_t'], cl,
                             fmt(mean([fnum(x.get('cpu_c')) for x in bucket]), '.0f'),
                             fmt(mean([fnum(x.get('skin_c')) for x in bucket]), '.1f'),
                             fmt(fnum(bucket[-1].get('batt_c')), '.1f'), bucket[-1].get('thermal_status') or '-',
                             fmt(mean([fnum(x.get('game_pct')) for x in bucket]), '.0f'),
                             max(set(cores), key=cores.count) if cores else '-',
                             fmt(mean([fnum(x.get('gx_pct')) for x in bucket]), '.0f'),
                             fmt(mean([fnum(x.get('fw_pct')) for x in bucket]), '.0f'),
                             fmt(mean([fnum(x.get('vi_fps')) for x in bucket]), '.1f'),
                             fmt(mean([fnum(x.get('vi_speed')) for x in bucket]), '.0f'),
                             fmt(mean([fnum(x.get('vi_draws')) for x in bucket]), '.0f')])
            if r is None:
                break
            bucket = [r]
            while r['_el'] >= nxt:
                nxt += ARGS.timeline
        names = '/'.join('p%d' % p for p in order)
        blocks.append(('table', Table(['el s', 'battle s', names + ' cur/max MHz', 'cpu C', 'skin C', 'batt C',
                                       'thermal', 'game %', 'game core', 'gx %', 'fw %', 'fps', 'speed %', 'draws'],
                                      srow, 'sampler timeline (every %d s)' % ARGS.timeline)))


def compare(entries, blocks, title):
    """entries: [(label, metrics-by-segment)]"""
    head = ['', ''] + [lab for lab, _ in entries]
    base_lab = entries[0][0]
    head += ['delta %s vs %s' % (lab, base_lab) for lab, _ in entries[1:]]
    rows = []
    for seg, k in CMP_ROWS:
        lab, f, better = ROWDEF[k]
        vals = [m[seg].get(k) for _, m in entries]
        if all(v is None for v in vals):
            continue
        rows.append([seg, lab] + [fmt(v, f) for v in vals] +
                    [delta_text(vals[0], v, f, better) for v in vals[1:]])
    blocks.append(('table', Table(head, rows, title)))


def comparability(runs, blocks):
    notes = []
    def differ(name, vals):
        if len(set(vals)) > 1:
            notes.append('%s differs: %s' % (name, '; '.join('%s=%s' % (r['label'], v or '-') for r, v in zip(runs, vals))))
    differ('settings', [r['info'].get('settings', '') for r in runs])
    differ('env.txt', [', '.join(r['info'].get('env', [])) for r in runs])
    differ('debug.basara.env', [r['meta'].get('debug_basara_env', '') for r in runs])
    differ('device', [r['info'].get('device', '').split(', cpu max')[0] for r in runs])
    differ('app build (expected only when the build is the variable)', [app_build(r['meta']) for r in runs])
    ex = [run_extras(r) for r in runs]
    differ('power source', [e.get('plugged') for e in ex])
    bs = [e.get('batt_start') for e in ex if e.get('batt_start') is not None]
    if len(bs) > 1 and max(bs) - min(bs) > 1.0:
        notes.append('battery temperature at the start differs by %.1f C (%s): let the phone cool to within '
                     '1 C of the baseline' % (max(bs) - min(bs), ', '.join(
                         '%s=%.1f' % (r['label'], e['batt_start']) for r, e in zip(runs, ex)
                         if e.get('batt_start') is not None)))
    for r in runs:
        b = r.get('metrics', {}).get('battle', {}).get('seconds') or 0
        if b < 180:
            notes.append('%s has only %.0f s of battle (protocol: 3+ minutes)' % (r['label'], b))
    blocks.append(('p', 'comparability:\n' + ('\n'.join('  * ' + n for n in notes) if notes else
                                              '  same settings, env.txt, debug.basara.env, app build, power source '
                                              'and start temperature')))


def render(blocks, md=False):
    out = []
    for kind, val in blocks:
        if kind == 'h1':
            out.append(('# ' + val) if md else ('=' * 100 + '\n' + val + '\n' + '=' * 100))
        elif kind == 'h2':
            out.append(('## ' + val) if md else ('== ' + val + ' ' + '=' * max(3, 96 - len(val))))
        elif kind == 'p':
            out.append(('```\n' + val + '\n```') if md else val)
        elif kind == 'table':
            out.append(val.md() if md else val.text())
    return '\n\n'.join(out) + '\n'


def busy_arg(v):
    if v == 'auto':
        return v
    try:
        n = int(v)
    except ValueError:
        raise argparse.ArgumentTypeError('auto or a whole number')
    if n < 0:
        raise argparse.ArgumentTypeError('auto or a whole number')
    return n


def main():
    global ARGS, BUSY
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('runs', nargs='+', help='recorder run folders, b-bench.sh run folders or bare console.log files')
    ap.add_argument('--md', help='Markdown output (default: report.md in the run folder, or compare_*.md)')
    ap.add_argument('--busy-draws', type=busy_arg, default='auto',
                    help='GX draws a frame that make a window battle (default auto, see the top of this file)')
    ap.add_argument('--cold', type=float, default=60.0, help='cold = the first N s of battle')
    ap.add_argument('--warm', type=float, default=240.0, help='warm = battle after N s of battle')
    ap.add_argument('--timeline', type=float, default=30.0, help='timeline step in seconds')
    ARGS = ap.parse_args()
    try:
        sys.stdout.reconfigure(encoding='utf-8')
    except AttributeError:
        pass
    runs = []
    for p in ARGS.runs:
        if not os.path.exists(p):
            sys.exit('not found: ' + p)
        runs.append(load_run(p))
    labels = [r['label'] for r in runs]
    for i, r in enumerate(runs):          # unique labels
        if labels.count(r['label']) > 1:
            r['label'] = '%s#%d' % (r['label'], i + 1)
    BUSY, how = busy_threshold(runs)
    for r in runs:
        classify(r)
    blocks = [('h1', 'B2H bench: ' + ', '.join(r['label'] for r in runs)),
              ('p', 'battle threshold: %d GX draws a frame (%s)' % (BUSY, how))]
    for r in runs:
        run_section(r, blocks)
    if len(runs) > 1:
        blocks.append(('h2', 'comparison'))
        comparability(runs, blocks)
        compare([(r['label'], r['metrics']) for r in runs], blocks, 'per run (deltas against the first run)')
        tags = []
        for r in runs:
            if r['tag'] not in tags:
                tags.append(r['tag'])
        if len(tags) < len(runs) and len(tags) > 1:
            pooled = []
            spread = []
            for t in tags:
                group = [r for r in runs if r['tag'] == t]
                segs = [segment(r) for r in group]
                ms = {s: metrics([w for g in segs for w in g[0][s]], [x for g in segs for x in g[1][s]],
                                 [x for g in segs for x in g[2][s]], group[0]['info']) for s in SEGS}
                pooled.append(('%s (%d runs)' % (t, len(group)), ms))
                fl = [r['metrics']['battle'].get('fps') for r in group if r['metrics']['battle'].get('fps')]
                if fl:
                    spread.append('%s: battle fps %s (spread %.1f)' % (t, ', '.join('%.1f' % x for x in fl),
                                                                       max(fl) - min(fl)))
            blocks.append(('p', 'run-to-run spread (a delta smaller than this is noise):\n' +
                           '\n'.join('  ' + s for s in spread)))
            compare(pooled, blocks, 'pooled by tag (deltas against the first tag)')
    text = render(blocks)
    print(text, end='')
    if ARGS.md:
        md_path = ARGS.md
    elif len(runs) == 1:
        r = runs[0]
        md_path = os.path.join(r['path'], 'report.md') if os.path.isdir(r['path']) else \
            os.path.splitext(r['path'])[0] + '.report.md'
    else:
        base = os.path.dirname(runs[0]['path']) if not os.path.isdir(runs[0]['path']) else \
            os.path.dirname(runs[0]['path'].rstrip('/\\'))
        name = 'compare_' + '_vs_'.join(re.sub(r'[^A-Za-z0-9._-]', '', r['label'])[:24] for r in runs[:4]) + '.md'
        md_path = os.path.join(base or '.', name)
    with open(md_path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(render(blocks, md=True))
    print('wrote ' + md_path)


ARGS = None
BUSY = 0
if __name__ == '__main__':
    main()
