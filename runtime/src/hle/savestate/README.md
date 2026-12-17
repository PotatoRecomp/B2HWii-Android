# Save states (test feature)

Save the whole game into a slot and load it back from the in-game menu. Ported to B2H on 2026-12-16 from SB3Utage's
test build (`feature/savestate` 6440552, 5c8c72e, 5e2bae1, design in `savestate_research_v2.md`, option (g),
the "rendezvous load"), with the engine split so the same files can serve both games.

## How it works (both games)

- **Where.** Only at the game's *frame head*: a point in the main thread's frame where every other guest thread
  is parked in an HLE wait. The wait HLEs note each park (`SaveStateNoteWait`: thread, kind, guest return
  address and SP, the queue, r4 where the wait's host code reads it, the interrupt level).
- **Save.** Guest RAM (MEM1, MEM2, the area past MEM1, the locked cache; all-zero 64 KiB blocks left out), every
  parked thread's park record and register file, the main thread's registers, and the host state the game sees:
  time base, interrupts, VI (32 words), AI DMA (8 words), the AX DSP mail state, the GX HLE state and TLUT
  objects, aurora's logical GX state, the game's mirrors, a NAND `/tmp` manifest. RAM is copied on the game
  thread; zstd 1 and the write run on a worker.
- **Load.** Read, checked and unpacked on the worker, applied at a frame head where the same threads park the
  same way (site, guest SP, guest stack chain, queue, r4, interrupt level) and main is at the same guest SP and
  chain. Parked threads get their saved registers in their fiber record, main in the live context; register
  guards made before the load skip their restore (`g_saveStateLoadEpoch`). No host stack is saved: the
  process's own parked host frames carry on, so a state survives an app restart.
- **Why the host frames are a valid continuation.** Every translated frame on a parked chain reloads all its
  register locals after the call it is parked in. The translator makes any call that can reach a thread switch
  a full synchronization fence: `RuntimeNativeGuestEffectAnalyzer.AnalyzeBoundaryFlags` marks natives that call
  `SelectThread`/`SwitchTo`/`InvokeDirectCpu` `RequiresCompleteContext`, `GuestAbiContractAnalyzer` ORs callee
  flags into the caller, `ResidencyBoundarySync.FromCalleeContract` turns it into a full flush and reload.
  `tools/b-savestate-sites.py` checks it at the sites a census names (B2H: the task waits 80151420 and 802BCAD4,
  CRI's 8040732C, 804073C4 and 804074A4 are all FULL in the 2026-12-16 shards). What a load cannot check is the
  host locals of *native* frames on a chain (the wait HLEs' are the park record's data, which it compares).

## SB3Utage and B2H compared

Same = the same file and function, the code ports verbatim. Diverged = same file name, other content.

| Area | SB3Utage | B2H | |
|---|---|---|---|
| Frame head | hook on sMain's update calling the fps apply 0x800EA558 from 0x800CC6D4 (`UtageFpsApply_HLE`, basara_frameskip.cpp), lr compared | native main loop `BasaraMainLoop_HLE_802be4f4` (basara_frameskip.cpp), right after the retrace wait 0x804070EC; lr is whatever the last guest call left, not compared | diverged (1087 vs 268 lines) |
| Main thread | 0x8097E918 | 0x805A0E98 (`kDefaultThreadContextAddr`, os_internal.h) | same name, other address |
| Threads at the frame head | 5 permanent: DVD poll and sSound StreamThread (OSSleepTicks), two MT loaders (OSReceiveMessage) | 4 cooperative tasks in their frame wait 802BF9D4 (OSSleepThread on slot+0x330), CRI V-sync 804072FC and 804073A4 (VIWaitForRetrace), CRI ADX server 804073FC (OSSuspendThread of itself), CRI idle 804072CC (a spin with no call that could never have run on this runtime, so a fiber never started: inferred, not seen); the rest unknown until a phone census | B2H-only: park kinds 3 (self-suspend) and 4 (fiber never ran) |
| OSSleepThread HLE | os_sleep.cpp at 805C3640 | os_sleep.cpp at 8036391C | same |
| OSSleepTicks HLE | registered (805C3A20) | not linked | diverged |
| Settling before a save | `PreemptAtSafePoint` (deliver due timers, run higher-priority threads) | none in the runtime; the frame head follows main's retrace wait, where every other thread had the CPU | Utage-only (`SaveStateGame::settle` hook) |
| fiber_manager.{h,cpp} | | | same but addresses (+ Utage's OSExitThread) |
| Register guards (abi_bridge.h) | | | same; B2H adds cheats/topcam/cockpit in `ApplyRuntimeCallOptions` |
| Time base (ppc_helpers.cpp `GetTimeBase`) | | B2H also caches the mftbu/mftb sequence | same function |
| VI (`ViState`) | | | same fields, `VI_SaveStateWords` verbatim |
| AI DMA (`g_ai`, audio.cpp) | | | same, `Audio_SaveStateWords` verbatim |
| AX DSP (ax_mix.cpp) | | B2H adds idle-PB skipping | same members, `SaveStateBytes`/`LoadStateBytes` verbatim |
| GX HLE globals (gx_internal.h) | | | same (addresses differ) |
| Display-list scan cache (gx_dl.cpp) | slot table + records | `unordered_map` entries | diverged: `GxSaveStateResetCaches` differs |
| Z scale (gx_transform.cpp) | GXSetZScaleOffset HLE keeps set/mul/offset | not linked: a no-op `GxSaveStateZScale` | diverged |
| aurora command_processor.cpp | one tree | two: aurora/ (libmain.so) and aurora10/ (libmain10.so, no `xfNumNormals`) | B2H blob in both trees; `aurora_savestate_gx_layout` refuses the other's |
| GX thread | `AuroraGxThread*` | same API in both trees | same |
| NAND (nand_internal.h) | `NandPendingCallbackCount` | added | same function |
| DVD | synchronous reads | synchronous reads; translation patch as an overlay root | same; `DVD_SaveStateFingerprint` new in both |
| Movies | MT movie object (0x808F34A8) | Sofdec, refused while basara_movie.cpp converted a picture in the last 0.5 s | game hook |
| Scene label | player camera's class (uPlCamera) | battle camera update 8004FE9C seen by the top-down camera hook | game hook |
| Host mirrors | fps/wait/movie-wait, camera and lock-on caches | top-down camera and HUD-anchor caches reset on load | game hook |
| LAN | DetClock check | DetClock + `NetplaySession::Active()` | B2H hook |
| JNI | `io_github_dezer04_sb3utage` | `com_shiinobu_basara` | game file |
| UI | Settings > Save State | pause menu "Save State" + a Save State category, Settings > System toggle | B2H's new menu |

## Files

Shareable verbatim (no game address in them):

- `runtime/src/hle/savestate/savestate_hooks.h`: what the runtime calls or provides.
- `runtime/src/hle/savestate/savestate_format.h`: header, chunks, sparse RAM, chain hash, park matching, notes.
- `runtime/src/hle/savestate/savestate_core.h`, `savestate_core.cpp`: the engine and the `SaveStateGame` hooks.
- `runtime/tests/savestate_format_tests.cpp`, `tools/b-savestate-sites.py`.
- Functions that are identical in both runtimes: the epoch in `abi_bridge.h`, `ForEachFiberForSaveState`,
  `GuestFiber::started` and the `callerContext` change in fiber_manager, `SaveStateTimeBase`/`SetTimeBase`,
  the notes in os_sleep.cpp/os_thread.cpp and the r4 marks in os_message.cpp/os_thread.cpp,
  `VI_SaveStateWords`, `Audio_SaveStateWords`, `AxDspHle::SaveStateBytes`/`LoadStateBytes`,
  `NandPendingCallbackCount`, `DVD_SaveStateFingerprint`, the aurora blob (aurora/ tree).

Game-specific: `runtime/src/hle/savestate/savestate_b2h.cpp` (hooks, JNI), the frame-head call, the
`GxSaveStateResetCaches` and `GxSaveStateZScale` bodies, the movie/topcam/cockpit helpers, the Java UI.

SB3Utage would take the four shared files in place of `hle/savestate.cpp` plus a `savestate_utage.cpp`: magic
of its own, `frameHeadLr` 0x800CC6D4, `idleSite` its four sites (8065FDA0, 807409A8, 807262E4, 80726A18),
`busy` its `MovieOpen`, `sceneLabel` the uPlCamera check, mirrors `UtageSaveStateMirrors`, `settle`
`PreemptAtSafePoint(kPreemptGetTime)`, its JNI names; and the shared runtime edits above (its states of
schema 1 are refused by schema 2).

## Turning it on and testing

- In the game: Pause > Settings > System > **Save States (Experimental)**. The pause screen then has
  **Save State**, opening the category with slots 1-3: each row has Save, Load, Delete and Rename (a save over a
  used slot, a load and a delete confirm first; the row shows the scene and time, and the name Rename gave it).
  A load that works shows no message; a refused or failed one says why.
  Hidden in LAN games. env.txt `BASARA_SAVESTATE=1` shows it whatever the setting says; `BASARA_SAVESTATE=0`
  turns it off in the runtime too.
- Files: `Basara2Heroes/States/slotN.sbs` (+ `.json` summary; the app adds `"name"` there on Rename and puts it
  back after a save over that slot, the runtime never reads it), the game save backed up before every load in
  `States/nand_backup` (last five).
- Test switches (env.txt): `BASARA_STATE_REQ=/sdcard/Basara2Heroes/state.req` (write `save 1` / `load 1` into
  that file), `BASARA_STATE_SCRIPT=30:save1,60:load1` (seconds from the first frame head),
  `BASARA_STATE_SHOTS=<dir>` (a frame capture after each), `BASARA_STATE_IDLE_SITES=<hex,...>`,
  `BASARA_STATE_MOVIES=1`, `BASARA_STATE_ANY_BUILD=1`.
- The log: `savestate: census ...` at every save and at the first refusal of a request (every thread's state,
  park and callers), `SAVED`/`LOADED` lines with timings. Feed a log to `tools/b-savestate-sites.py`.
- Host checks: `bash tools/b-savestate-tests.sh <third_party>` (format tests; the AX DSP state saved, other
  frames played, loaded: the same mails, speaker blocks and guest bytes).

A state is refused when it is another game's or schema, the disc's file table or the patch differ, the state
layout differs, or another libmain build made it (`BASARA_STATE_ANY_BUILD=1` lets that one through).

## Known gaps

- No phone census yet: which B2H threads park where at the frame head is read from the code, not measured.
- Loads need the same parks: a state saved during an unusual frame (a loader thread mid-load) may only load in a
  frame like it. Refusals say why in the toast and the log.
- Native frames on a chain keep host locals a load cannot compare (the main loop's own pacing locals are fine).
- Not saved: input host state (KPAD filters, live anyway), the audio stretcher's buffered output (a few ms of the
  old sound), aurora's GPU-only copy textures (dropped; an EFB-copy effect redraws on the next frame).
- States do not move between renderers (WebGPU 1.1 / 1.0) or app builds by default.
