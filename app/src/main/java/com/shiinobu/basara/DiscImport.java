package com.shiinobu.basara;

import java.io.IOException;

/** Unpacks the player's ISO or RVZ into the game folder, or looks into it (libbasara_disc.so, runtime/disc). */
final class DiscImport {
    static {
        System.loadLibrary("basara_disc");
    }

    private DiscImport() {}

    interface Listener {
        /** False stops the extraction. Called on the extracting thread. */
        boolean onProgress(long done, long total);
    }

    /** What extract returns when the listener stopped it. */
    static final String CANCELLED = "";

    /** The disc's first 8 bytes (game ID and revision); thrown when the file can't be read as a disc. */
    static native byte[] readHeader(int fd) throws IOException;

    /** Null when the game is in `outDir`, CANCELLED, or why it failed. */
    static native String extract(int fd, String outDir, long freeBytes, Listener listener);

    /** The sizes of the game's files at `paths` ("files/linkData.afs"), -1 for one it lacks; thrown as readHeader. */
    static native long[] fileSizes(int fd, String[] paths) throws IOException;

    /**
     * The game in the image at `fd`, for gameFileSize and readGameFile until closeGame (the fd stays open
     * meanwhile): the translation patch reads the original archives from it (GamePatch). Thrown as readHeader.
     */
    static native long openGame(int fd) throws IOException;

    /** The size of the game's file at `path` ("files/linkData.afs"), or -1 when it has none. */
    static native long gameFileSize(long game, String path);

    /** `length` bytes at `offset` of the game's file at `path` into the start of `buffer`. Any thread. */
    static native void readGameFile(long game, String path, long offset, byte[] buffer, int length) throws IOException;

    static native void closeGame(long game);
}
