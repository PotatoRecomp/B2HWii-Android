package com.shiinobu.basara;

/**
 * The game this app plays: the per-game values the tools shared with Utage read (the recorder's folder,
 * the Gecko code file, the mod packages), so their own files stay the same in both trees; Utage's GameInfo
 * holds S3HJ08's. The runtime's counterpart is runtime/include/game_profile.h, aurora's is
 * aurora/lib/game_profile.hpp.
 */
final class GameInfo {
    private GameInfo() {}

    /** The disc's game ID (Wii NTSC-J). */
    static final String ID = "RBSJ08";
    /** The game's name, as players know it. */
    static final String TITLE = "Sengoku BASARA 2 Heroes";
    /** The app's folder on shared storage, also its folder in Movies. */
    static final String HOME = AppFiles.HOME;
    /** The start of the names of files the app makes for the player: B2H_20261216_093000.mp4. */
    static final String FILE_PREFIX = "B2H";

    // Gecko codes (GeckoCodes.check, which mirrors runtime/src/gecko.cpp; the runtime's values are in
    // runtime/include/game_profile.h and must stay the same).
    /** .init to the end of .text: a code writing here would change the game's code, recompiled in this port. */
    static final int GECKO_CODE_LO = 0x80004000, GECKO_CODE_HI = 0x804931E0;
    /** Where a code may write: the game's data sections, and the MEM1 heap as on a Wii. */
    static final long[][] GECKO_DATA = {
            {0x804AA2E0L, 0x80663100L},  // .data, .bss, .sdata, .sbss
            {0x8067B820L, 0x817FF8A0L},  // __ArenaLo to the MEM1 arena top
    };
}
