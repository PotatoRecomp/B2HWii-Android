// Save states for Sengoku BASARA 2 Heroes (RBSJ08): this game's hooks into the shared engine
// (savestate_core.cpp) and the app's bridge. Test feature, off by default: the in-game menu shows it under
// Settings > System > Save States (Experimental), env.txt BASARA_SAVESTATE=1 shows it whatever the setting
// says and BASARA_SAVESTATE=0 turns it off in the runtime too.
//
// The frame head is in the native main loop (basara_frameskip.cpp, right after the retrace wait), not a hook
// on a guest call: ctx->lr there is whatever the last guest call left, so it is not compared. Where the other
// threads park, read from the generated code (base_common shards, 2026-12-16):
//  - the 4 cooperative tasks (slots at 0x80574518, OSThread at +0x18) in their frame wait, the native
//    802BF9D4 (hle/basara_taskwait.cpp), which sleeps on slot+0x330 through OSSleepThread: kind 1, lr the
//    task's call of 802BF9D4 (0x80151420 is one), every caller frame reloading all its registers after it;
//  - CRI's V-sync threads 804072FC and 804073A4 in VIWaitForRetrace (kind 1 on the retrace queue, lr
//    0x8040732C and 0x804073C4);
//  - CRI's ADX server 804073FC suspending itself after each pass (kind 3, lr 0x804074A4);
//  - CRI's idle loop 804072CC is created but never runs (it is a spin with no call: it would hang the game
//    thread), so it is a fiber that never started (kind 4).
// No census from a phone yet: the engine logs one at every save and at a refused request ("savestate:
// census"), and BASARA_STATE_IDLE_SITES=<hex,hex,...> limits saves to frame heads where every park is at one
// of those return addresses (unset: any noted park; a load still needs the very same parks).
#include "hle/savestate/savestate_core.h"
#include "hle/savestate/savestate_format.h"

#include "netplay_session.h"
#include "runtime_log.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(__ANDROID__)
#include <jni.h>
#endif

// Elsewhere in this game's HLE.
bool BasaraMovie_Playing();              // hle/basara_movie.cpp
int BasaraTopCam_SceneHint();            // hle/basara_topcam.cpp
void BasaraTopCam_SaveStateReset();
void BasaraCockpit_SaveStateReset();     // hle/basara_cockpit.cpp

namespace {

constexpr uint32_t kMirrorsVersion = 1;

// BASARA_STATE_IDLE_SITES: the return addresses that count as idle, read once.
const std::vector<uint32_t>& IdleSites() {
    static const std::vector<uint32_t> sites = [] {
        std::vector<uint32_t> out;
        const char* v = std::getenv("BASARA_STATE_IDLE_SITES");
        for (const char* p = v; p != nullptr && *p != '\0';) {
            char* end = nullptr;
            const unsigned long site = std::strtoul(p, &end, 16);
            if (end == p) break;
            out.push_back(static_cast<uint32_t>(site));
            p = *end == ',' ? end + 1 : end;
        }
        if (!out.empty()) RT_LOGF(RT_TAG_RUNTIME, "savestate: %zu idle sites from BASARA_STATE_IDLE_SITES\n", out.size());
        return out;
    }();
    return sites;
}

bool IdleSite(uint32_t lr) {
    const auto& sites = IdleSites();
    if (sites.empty()) return true;
    for (uint32_t site : sites) {
        if (site == lr) return true;
    }
    return false;
}

// A movie (Sofdec) is refused as SB3Utage refuses its own: its decoder threads park at their own sites and
// its player's host side (aurora's movie-texture hint) was never examined. BASARA_STATE_MOVIES=1 lets it go.
bool Busy(std::string& why) {
    static const bool s_movies = [] {
        const char* v = std::getenv("BASARA_STATE_MOVIES");
        return v != nullptr && v[0] == '1';
    }();
    if (!s_movies && BasaraMovie_Playing()) {
        why = "a movie is playing";
        return true;
    }
    return false;
}

std::string SceneLabel() {
    switch (BasaraTopCam_SceneHint()) {
    case 1: return "battle";
    case 2: return "battle-cutscene";
    default: return "menu";
    }
}

// Nothing of this game's host mirrors needs keeping (the frame pacing in the main loop restarts by itself);
// the chunk carries a version word so a later build can add some.
void CaptureMirrors(std::vector<uint8_t>& out) {
    SaveStateFormat::Writer{out}.Pod(kMirrorsVersion);
}

// After a load: the per-session caches of guest addresses start over (the cameras the top-down view follows,
// the HUD anchors moved out of the Fill 2D squeeze), so they never write through another session's address.
bool RestoreMirrors(const uint8_t* p, size_t n) {
    BasaraTopCam_SaveStateReset();
    BasaraCockpit_SaveStateReset();
    uint32_t version = 0;
    SaveStateFormat::Reader rd{p, p != nullptr ? n : 0};
    return rd.Pod(version) && version == kMirrorsVersion;
}

// LAN play runs every device in lockstep from power-on (netplay_session.h): a load on one would part them.
bool SessionBlocks(std::string& why) {
    if (!NetplaySession::Active()) return false;
    why = "not in LAN play";
    return true;
}

SaveStateGame MakeGame() {
    SaveStateGame g;
    g.magic = "B2HSTATE";
    g.name = "B2H";
    g.frameHeadLr = 0;
    g.idleSite = &IdleSite;
    g.busy = &Busy;
    g.sceneLabel = &SceneLabel;
    g.captureMirrors = &CaptureMirrors;
    g.restoreMirrors = &RestoreMirrors;
    g.sessionBlocks = &SessionBlocks;
    return g;
}

const SaveStateGame g_b2h = MakeGame();
const bool g_registered = (SaveStateRegisterGame(&g_b2h), true);

} // namespace

#if defined(__ANDROID__)
extern "C" {
// GameActivity.nativeStateRequest(op, slot): op 1 save, 2 load, slot 1-3. False when another one still runs,
// in LAN play, or with BASARA_SAVESTATE=0 (the result says which).
JNIEXPORT jboolean JNICALL Java_com_shiinobu_basara_GameActivity_nativeStateRequest(JNIEnv*, jclass, jint op, jint slot) {
    return SaveStateRequest(op, slot) ? JNI_TRUE : JNI_FALSE;
}

// GameActivity.nativeStateResult(): "" while one runs, else "<saved|loaded|fail|nosave|noload|busy|off>|slot|..."
// once (then "" again).
JNIEXPORT jstring JNICALL Java_com_shiinobu_basara_GameActivity_nativeStateResult(JNIEnv* env, jclass) {
    return env->NewStringUTF(SaveStateTakeResult().c_str());
}
} // extern "C"
#endif
