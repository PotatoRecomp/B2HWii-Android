#pragma once

// Save states, the engine's API for a game (savestate_<game>.cpp) and the app bridge. Shared verbatim
// between the games of this runtime family; see savestate_core.cpp for the design.
//
// A game registers one SaveStateGame at static initialisation (SaveStateRegisterGame) and calls
// SaveState_FrameHead from the one place in its frame where every guest thread but the frame's own is
// parked (savestate_hooks.h). Everything else (the file, the threads, the subsystems' host state, the
// requests and the worker) is the engine's.

#include "hle/savestate/savestate_hooks.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct SaveStateGame {
    // Eight characters at the start of a state file: a state of another game is refused by its magic.
    const char* magic = nullptr;
    // Short name for the log ("B2H", "SB3Utage").
    const char* name = nullptr;
    // The main thread's ctx->lr at the frame head, compared at a load (0: not compared, e.g. a frame head
    // inside a native loop, where lr is whatever the last guest call left).
    uint32_t frameHeadLr = 0;
    // A park at this return address counts as idle: a save waits for a frame head where every parked
    // thread is idle, so its state loads from any idle scene (null: any noted park will do; the census in
    // the log then shows which sites a game has).
    bool (*idleSite)(uint32_t lr) = nullptr;
    // The game's own reasons not to save or load at this frame head (a movie...): true, with `why`.
    bool (*busy)(std::string& why) = nullptr;
    // A short label for the slot list (at most 15 characters).
    std::string (*sceneLabel)() = nullptr;
    // The game's host-side mirrors of guest state (its HOOK chunk), and putting them back; restoring also
    // starts every per-session cache of guest addresses over. Either may be null.
    void (*captureMirrors)(std::vector<uint8_t>& out) = nullptr;
    bool (*restoreMirrors)(const uint8_t* p, size_t n) = nullptr;
    // A session the state would break (B2H: a LAN game): true, with `why`. Checked at the request too.
    bool (*sessionBlocks)(std::string& why) = nullptr;
    // Before each try at a frame head: what a real console would have done by now (SB3Utage: deliver due
    // sleep timers and let higher-priority ready threads run, OsHleInternal::PreemptAtSafePoint). Null where
    // the frame head already follows a wait of the main thread (B2H).
    void (*settle)() = nullptr;
};

// Static initialisation of the game's file.
void SaveStateRegisterGame(const SaveStateGame* game);

// The app: op 1 save, 2 load, slot 1..SaveStateSlots(). False (and a "busy|..." or "off|..." result) when
// another one still runs or save states are off (BASARA_SAVESTATE=0).
constexpr int kSaveStateOpSave = 1;
constexpr int kSaveStateOpLoad = 2;
int SaveStateSlots();
bool SaveStateRequest(int op, int slot);
// "" while one runs, else once "<saved|loaded|fail|nosave|noload|busy|off>|slot|detail...".
std::string SaveStateTakeResult();
