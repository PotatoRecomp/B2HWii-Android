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
}
