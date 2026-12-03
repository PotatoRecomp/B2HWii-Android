# Basara 2 Heroes benchmark and A/B protocol

Ported from SB3Utage's `tools/u_bench.md`, `u_bench_record.sh` and `u_bench_report.py`. All the
commands run from the repo root in Git Bash on Windows.

## The tools and how they fit together

| Tool | What it does |
|---|---|
| `tools/b-bench.sh SECONDS OUT "ENV;ENV"` | The scripted battle. It starts the game with `debug.basara.env` = `BASARA_FRAMESKIP=0;BASARA_LOG_FPS=1;` plus your variables. It passes the no-save dialog and lets the title-idle demo battle run, so every run gets the same load without anyone touching the phone. Then it force-stops the game and pulls the run folder. |
| `tools/b-bench-record.sh` | The sampler. Once a second it records clocks, temperatures, thermal and battery state, and which core the game threads run on and how busy they are. It waits for the game and stops when the game exits. Then it pulls that run's `console.log`, the `env.txt` the game read, and `meta.txt` (app version, install time, `debug.basara.env`). |
| `tools/b-bench-report.py` | The report. It takes one or more runs and splits battle from light play and cold from warm. With two or more runs it adds a side-by-side table with deltas, and it pools runs that share a tag. |

The recorder replaces nothing; it adds the phone-side picture to `b-bench.sh`'s run. Close the game,
start the recorder (it waits for the game), then start `b-bench.sh`. When `b-bench.sh` force-stops the
game at the end, the recorder sees the game exit and finishes its run folder. A recording that starts
while the game is still running ends at `b-bench.sh`'s first force-stop.

The older single-purpose scripts still work, and the report reads their output:

- `b-redmi-bench.sh`: the title demo on the Redmi, with a Play tap and SurfaceFlinger's composition.
- `b-redmi-record.sh`: a played session, `console.log` only.
- `b-dawn-ab.py MIN LOG...`: a one-line battle summary.

You can pass the report a bare `console.log` or a folder that `b-bench.sh` pulled (it finds
`log/console.log` inside).

**adb:** `b-bench.sh` and the `b-redmi-*` scripts call `third_party/android-emu/platform-tools/adb.exe`,
which not every checkout has. The recorder uses `$ADB`, else `adb` on PATH. On this PC that is
`E:/Installers/andr_1/platform-tools/adb.exe`. **Give both the same adb**, either by setting
`ADB=third_party/android-emu/platform-tools/adb.exe` or by putting the same platform-tools in both
places. Two adb clients of different versions keep restarting each other's server, and the connection
drops mid-run. `b-bench.sh` defaults to the Redmi's serial, so pass `SERIAL=` for any other phone.

## Before you start

- **Use the same build** for A and B, except for the one thing under test. Many questions need no new
  build: a `debug.basara.env` or `env.txt` toggle is enough (see below). The recorder writes the app's
  version, versionCode and install time to `meta.txt`, and the report flags runs that differ.
- **`BASARA_LOG_FPS` must be set.** Without it the log has no `[vi] fps` / `[vi] game steps` /
  `[vi] system` lines, and the report can only use the 10 s summaries.
  - `b-bench.sh` sets it, and the Beta turns it on by itself (`[runtime] beta build: frame timing log on`).
  - Any value turns it on, `0` included, because `vi.cpp` only checks that it is set.
- **Turn on "All files access" for the app.** Without it the log goes to
  `Android/data/<package>/files/Logs/console.log`, a single file replaced at every start, and the
  recorder can't find it.
  - Release: `/sdcard/Basara2Heroes/Logs/<yyyy-MM-dd_HH-mm-ss>/log/console.log`.
  - Beta (`com.shiinobu.basara.beta`): `/sdcard/Basara2Heroes-Beta/...`.
- **Keep the settings the same**: frameskip, resolution, dynamic resolution, thermal control, GX
  Thread, vsync and the rest. The `[runtime] settings:` line must match, and the report lists
  differences under "comparability".
  - The 30 FPS Lock and Frameskip skip only drawing: the logic still runs 60 steps a second. So the
    report shows "game steps a second" and "speed %" next to fps.
  - `b-bench.sh` forces `BASARA_FRAMESKIP=0` (0 off, 1 auto, 2 30 fps lock).
- **Keep the charging state the same.** USB charging heats the phone and changes the clocks it
  sustains. Use Wi-Fi adb when you can (`adb pair` / `adb connect IP:PORT`, then pass `IP:PORT` as the
  serial). If USB is the only option, keep it plugged in for every run, A and B alike. The recorder
  logs the power source every 10 s.
- Use the same screen brightness, close other apps and keep the room temperature steady.

## The protocol

1. **Cool down before each run.** Wait until the battery is within 1 C of the baseline (the first
   run's start temperature) and the thermal status is 0:
   `adb -s SERIAL shell "dumpsys battery | grep temperature"` (tenths of a degree). The report warns
   when two runs start more than 1 C apart.
   - The Poco X6 throttles hard when hot: its big cores drop to about 1.2–1.5 GHz. A warm phone can
     cost more than the change under test, and the report shows it as "% samples big max below hw max".
2. **Interleave the runs: A, B, A, B** (at least two of each). This spreads drift in room
   temperature, battery level and background work across both.
   - Give runs of the same variant the same TAG. The report then pools them per tag and prints the
     run-to-run spread. A delta smaller than that spread is noise.
3. **Run the same scripted battle every time**: `tools/b-bench.sh` with the same SECONDS.
   - Boot, title and dialog take the first minute or so, so use 360 or more.
   - The report treats the first 60 s of battle as cold and battle after 240 s of battle as warm. It
     notes runs with less than 3 minutes of battle; a run with less than 4 minutes has no warm figures.
   - For a played session, play the same stage, route and enemy groups each run. The report also
     normalises cost per GX draw and per draws-a-frame bucket, which removes some scene differences.

## Recording

```sh
# terminal 1: the sampler (no limit: it stops when b-bench.sh force-stops the game)
ADB=third_party/android-emu/platform-tools/adb.exe bash tools/b-bench-record.sh 192.168.1.20:5555 A generated/b/bench
# terminal 2: the scripted battle; the variable under test is the third argument
SERIAL=192.168.1.20:5555 bash tools/b-bench.sh 360 generated/b/bench/pull_A1 ""
# after cooling down, the same with B
ADB=... bash tools/b-bench-record.sh 192.168.1.20:5555 B generated/b/bench
SERIAL=192.168.1.20:5555 bash tools/b-bench.sh 360 generated/b/bench/pull_B1 "BASARA_CPU_HELPERS=0"
```

- **Output:** each run goes to `OUTDIR/<TAG>_<date-time>/` (`generated/` is git-ignored):
  `samples.tsv` (one row a second), `samples.raw.txt`, `meta.txt`, `console.log`, `env.txt`, and
  `profile-stacks*.txt` when `BASARA_PROFILE` ran.
- **Stopping:** the recorder stops at SECONDS (the 4th argument), on Ctrl-C, or when the game exits
  or restarts.
- **Live status:** it prints a status line every 10 s: clocks (cur/max and hardware max), CPU and
  battery temperature, thermal status, power source, CPU % and core of the game thread (`SDLThread`),
  `GxThread` and `FrameWorker`, and fps, draws and game speed.
- **`debug.basara.env` length:** the property holds 91 characters, and `b-bench.sh` uses 36 of them.
  For longer sets, or on phones whose SELinux keeps `debug.*` properties from apps, use `env.txt`.
- **`--profile`:** adds one 20 s simpleperf cpu-cycles:u profile once the battle is busy
  (`profile_flat.data`).
  - It needs a debuggable or profileable build. The release APK is neither: there is no
    `<profileable>` in `AndroidManifest.xml`.
  - It costs some CPU, so do not compare a profiled run against an unprofiled one.
  - The in-game alternative is `BASARA_PROFILE=<start s>:<length s>`. It writes
    `profile-stacks.txt`, which the recorder pulls; read it with `b-prof-cat.py`.
- **Environment variables:**
  - `ADB`.
  - `APP` or `PKG`: the package. The default is `com.shiinobu.basara`; the Beta is `com.shiinobu.basara.beta`.
  - `HOMEDIR`: the folder in `/sdcard`, `Basara2Heroes` (`-Beta` for the Beta).
  - `BUSY_DRAWS`: the draws that trigger `--profile`, default 1000.
  - `HEAVY_EVERY`: the `dumpsys` interval in samples.
  - `PROFILE_SECS`.

## Reporting

```sh
python -I tools/b-bench-report.py generated/b/bench/A_20261203-101500                   # one run
python -I tools/b-bench-report.py generated/b/bench/A_* generated/b/bench/B_*           # A/B, pooled per tag
python -I tools/b-bench-report.py generated/b/bench/pull_A1 some/console.log --md cmp.md   # b-bench.sh folders and bare logs
```

- **Output:** a plain-text report, also written as Markdown: `report.md` in the run folder,
  `compare_*.md` next to the runs, or `--md PATH`.
- **Options:** `--busy-draws` (`auto`), `--cold` (60), `--warm` (240), `--timeline` (30 s).

### The battle threshold (not measured for B2H yet)

A `[vi] fps` window counts as battle when its GX draws a frame reach the threshold. Utage uses 8000.
B2H's battle numbers have not been measured, so `--busy-draws auto` picks half the 90th percentile of
the draws of all the runs in one report, and at least 300. The no-save dialog draws 79. The threshold
is the same for every run of one report, and the report prints it at the top. Each run's header shows
its draws a frame (p10/p50/p90/max).

After the first runs, choose a number from those draws and the log timeline. Then pass
`--busy-draws N` to every report of the series, and `BUSY_DRAWS=N` to `--profile`.

### How to read the report

- **Windows:** each `[vi] fps` line covers 2 s. Its "draws" figure is GX draws a frame.
  - **battle**: windows at or over the threshold.
  - **light**: menus, story, loading and the title.
  - Windows after a suspend (`[runtime] suspend:`) are left out.
- **Frame times**:
  - The fps figure, `% over 20 ms` and the worst frame are exact.
  - p50/p90/p99 are estimates. Each window is rebuilt from its mean, standard deviation ("jitter"),
    worst frame and count over 20 ms.
- **game steps / speed %** come from the `[vi] game steps` line: the engine's own steps, against 60.
  With a skipped draw, fps falls while speed stays at 100%.
- **game thread cpu ms a frame** comes from the always-on 10 s summaries. When game ms is well above
  it, the game thread was waiting (pacing, locks), not computing. "scheduler idle" is the time no guest
  thread could run.
- **game us per GX draw** is the per-draw cost on the game thread. It compares builds fairly when
  scenes differ, and the draws-a-frame bucket table refines it.
- **gpu ms** comes from `[vkgpu] gpu:` (on unless `AURORA_VK_GPU_TIMING=0`). Some stock Adreno
  drivers report more GPU time than wall time. The renderer then stops trusting it, and the report
  says "gpu ms is not reliable".
- **FrameWorker** and **game waited for FrameWorker** come from `[vi] render:`. The **GxThread** rows
  appear only with GX Thread on (`BASARA_GX_THREAD=1` or the setting).
- **clusters MHz** comes from the game's `[vi] system` line: the current clock per cpufreq policy,
  little first. "% windows thermal control hot" counts windows marked `(hot)`.
- **Sampler rows** (`samples.tsv`):
  - Big-cluster current vs `scaling_max_freq` vs `cpuinfo_max_freq`. "% samples big max below hw
    max" shows a cap from thermal limits or vendor policy.
  - The cpu, skin and battery zones are read directly. The thermal status and cooling devices come
    from `dumpsys thermalservice`.
  - The game thread (busiest `SDLThread`), `GxThread` and `FrameWorker`: CPU % of one core and the
    core each one ran on.

## Toggles for A/Bs

`env.txt` holds one `NAME=value` a line. The game looks for it in the run's `log/` folder, the run
folder, `Logs/` and then `/sdcard/Basara2Heroes/` (`runtime/src/main.cpp`), and reads the first one
it finds at start. Every applied line is echoed as `[runtime] env.txt: NAME=value`. The report prints
these lines and flags runs whose `env.txt` differs.

**Push `env.txt` with adb for A/B series, and don't edit it in the app during one.** Options set in
the app's own editor turn themselves off after 3 game starts (`DevTools.RUNS`), so an A, B, A, B
series would lose its toggle partway.
`debug.basara.env` (what `b-bench.sh` sets) is not echoed in the log, so the recorder saves it in
`meta.txt` and the report compares it.

| Toggle | Effect |
|---|---|
| `BASARA_CPU_BOOST=0` | No pinning of the game thread and no ADPF performance-hint session (`cpu_boost.cpp`). |
| `BASARA_CPU_HELPERS=0` / `fast` | `0` leaves `FrameWorker`/`SDLAudio` placement to the scheduler. `fast` puts `FrameWorker` and `GxThread` on the game thread's cluster (the default does that only on Android 10 phones with 4+ fast cores). |
| `BASARA_CPU_BOOST_PER_STEP=0` | Reports the whole presented frame to the hint session instead of one game step. |
| `BASARA_GX_THREAD=1` | GX Thread on (default off), whatever the setting says. |
| `BASARA_FRAMESKIP=0/1/2` | Frameskip off / auto / 30 fps lock, whatever the setting says. |
| `BASARA_DYNRES_JUMP=0` | Dynamic resolution steps one at a time instead of jumping on a GPU spike. |
| `BASARA_THERMAL=0` | The game's thermal control off. |
| `AURORA_VK_ADRENO_RULE=fixed` / `off` | The Adreno tier rule as meant / every stock Adreno trusted (default: tier 0 for all). |

The `[runtime] cpu boost:` and `[runtime] thermal` lines show what actually took effect, and the
report prints them in each run's header.
