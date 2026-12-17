package com.shiinobu.basara;

import android.content.Context;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * A game file the game could not read (runtime dvd.cpp FailDamagedGameFile, BASARA_DAMAGED_FILE_NOTE): the ISO, RVZ
 * or WBFS read in place is damaged or cut short there, or a file of the unpacked game, of the translation patch or
 * of a mod is missing or shorter than listed. The game used to get an error back and could retry forever (a frozen
 * screen: SB3 Utage's Infinix X6728 read a damaged RVZ 44,042 times); it ends now with this note, and the start
 * screen says which file and what to do, with Verify Game File. As Utage ef5e0ce / 2d88d10. The disc reader's
 * "looks damaged" line, when a game file is chosen or a patch installed, gets the same plain words.
 */
final class DamagedFile {
    private DamagedFile() {}

    /** The disc reader's message for a damaged image (runtime/disc/disc_extract.cpp kDamaged). */
    private static final String READER_DAMAGED = "That disc image looks damaged. Make the ISO or RVZ again from your disc.";
    /** The reader's trace code: its line, then the offset in the image it was reading (" [D555 @0x4D72F724]"). */
    private static final Pattern AT = Pattern.compile("@0x([0-9A-Fa-f]+)\\]");

    enum Source { IMAGE, GAME_FOLDER, PATCH, MOD }

    static final class Damage {
        final String file, host, error;
        final Source source;
        /** Where in the ISO or RVZ the damage is, 0-100, or -1. */
        final int percent;

        Damage(String file, String host, String error, Source source, int percent) {
            this.file = file;
            this.host = host;
            this.error = error;
            this.source = source;
            this.percent = percent;
        }
    }

    static File note(Context context) { return new File(context.getFilesDir(), "damaged_game_file"); }

    /** The note the last game left, removed; null when there is none. */
    static Damage take(Context context) {
        final File note = note(context);
        if (!note.isFile()) return null;
        String file = "", host = "", error = "", source = "";
        long size = 0;
        try (InputStream in = new FileInputStream(note)) {
            final byte[] bytes = new byte[8192];
            int n = 0;
            for (int got; n < bytes.length && (got = in.read(bytes, n, bytes.length - n)) > 0; ) n += got;
            for (String line : new String(bytes, 0, n, StandardCharsets.UTF_8).split("\n")) {
                final int colon = line.indexOf(": ");
                if (colon < 0) continue;
                final String value = line.substring(colon + 2).trim();
                switch (line.substring(0, colon)) {
                    case "file": file = value; break;
                    case "host": host = value; break;
                    case "error": error = value; break;
                    case "source": source = value; break;
                    case "image size":
                        try {
                            size = Long.parseLong(value);
                        } catch (NumberFormatException ignored) {
                        }
                        break;
                    default: break;
                }
            }
        } catch (IOException e) {
            return null;
        } finally {
            //noinspection ResultOfMethodCallIgnored
            note.delete();
        }
        // The patch's files are read over the game's (AppFiles.patchDir), a mod's from its layer (ModLayer: "mod",
        // a file the mods piece together); the rest is the unpacked game.
        final Source where = source.equals("image") ? Source.IMAGE
                : source.equals("mod") || host.contains("/mod-layers/") ? Source.MOD
                : host.contains("/patches/") ? Source.PATCH : Source.GAME_FOLDER;
        int percent = -1;
        final Matcher at = AT.matcher(error);
        if (where == Source.IMAGE && size > 0 && at.find()) {
            try {
                percent = (int) Math.min(100, Long.parseLong(at.group(1), 16) * 100 / size);
            } catch (NumberFormatException ignored) {
            }
        }
        return new Damage(file, host, error, where, percent);
    }

    /** What the player can do about a damaged ISO, RVZ or WBFS. */
    static String imageAdvice() {
        return Tr.t("This usually means the download or copy didn't finish or got corrupted. The app can't repair "
                + "it: download or copy the game file again, then choose the new one.");
    }

    /** The start screen's message for `damage`. */
    static String body(Damage damage) {
        final StringBuilder text = new StringBuilder();
        switch (damage.source) {
            case IMAGE:
                text.append(Tr.t("The game stopped because it couldn't read this file from your game file (ISO, "
                        + "RVZ or WBFS):")).append("\n").append(damage.file).append("\n\n");
                text.append(Tr.t("That part of the game file is damaged or missing."));
                if (damage.percent >= 0) {
                    text.append(' ').append(String.format(java.util.Locale.ROOT, Tr.t("It is at %d%% of the file."),
                            damage.percent));
                }
                text.append(' ').append(imageAdvice()).append("\n\n")
                        .append(Tr.t("Verify Game File checks the whole file and says what is wrong."));
                break;
            case PATCH:
                text.append(Tr.t("The game stopped because a file of the translation patch is missing or damaged:"))
                        .append("\n").append(damage.file).append("\n\n")
                        .append(Tr.t("Install the patch again in Manage Patches."));
                break;
            case MOD:
                text.append(Tr.t("The game stopped because a file a mod uses is missing or damaged:"))
                        .append("\n").append(damage.file).append("\n\n")
                        .append(Tr.t("Turn the mods off in Textures and Mods, or add them again."));
                break;
            default:
                text.append(Tr.t("The game stopped because one of the game's files on this phone is missing or "
                        + "damaged:")).append("\n").append(damage.file).append("\n\n")
                        .append(Tr.t("Full storage or a cleaner app can do this. Choose your game file (ISO or RVZ) "
                                + "again, and the app unpacks it anew."));
                break;
        }
        return text.toString();
    }

    /** For the log: where it was read from and the reader's own words with its trace code. */
    static String detail(Damage damage) {
        return damage.host + "\n" + damage.error;
    }

    /** Whether `message` is the disc reader's: the ISO or RVZ itself is damaged. */
    static boolean imageDamaged(String message) {
        return message != null && message.contains(READER_DAMAGED);
    }

    /**
     * Whether `message` is the disc reader's about the image's own bytes: damaged, unreadable or ending early
     * (its words are never translated, so this holds in any language). Install Again or Try Again won't help there.
     */
    static boolean readProblem(String message) {
        return message != null && (message.contains(READER_DAMAGED) || message.contains("Couldn't read all of that file")
                || message.contains("file is incomplete"));
    }

    /** `message` with the disc reader's "looks damaged" line in plain words, in the player's language. */
    static String explain(String message) {
        if (message == null || !message.contains(READER_DAMAGED)) return message;
        return message.replace(READER_DAMAGED, Tr.t("Your game file (ISO, RVZ or WBFS) is damaged or not complete: "
                + "part of it can't be read.") + " " + imageAdvice());
    }
}
