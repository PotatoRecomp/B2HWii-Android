package com.shiinobu.basara;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.view.WindowManager;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Verify Game File: whether the player's game is whole and undamaged, so a game that stops or freezes can be told
 * from a bad download. It is about integrity, not about being the original disc: a translated ISO rebuilt with new
 * hashes (the Indonesian patch's ISOs, anything WIT made) is good, never "bad".
 * <ul>
 * <li>A game file read in place (ISO, WBFS, RVZ, NKit): libbasara_disc checks the Wii hash tree of every block that
 * holds the game's files (DiscImport.verify), reading every byte of them on the way. The same H3 table as the
 * original disc's means every checked byte is the original's.</li>
 * <li>The unpacked game (Extract): every file the folder's own file table lists is there, not empty and reads; each
 * one's SHA-1 against the original disc's tells original from changed (an unpacked folder keeps no hashes, so
 * changed can't be told from damaged that still reads).</li>
 * <li>The translation patch in use: its files are all there, their bytes add up and they read.</li>
 * </ul>
 * The result goes to verify_game.txt (Share Log carries it) and the app's log, and to a sheet that says what to do.
 */
final class GameCheck {
    private GameCheck() {}

    /** SHA-1 of the original RBSJ08 disc's H3 table (its TMD's content hash): one value for its whole contents. */
    static final String ORIGINAL_H3 = "0b7995c1290fcf2bda3580f6390b2a37f821dd67";

    /** The original disc's files as the app unpacks them: path, size, SHA-1. */
    private static final String[][] ORIGINAL_FILES = {
            {"sys/boot.bin", "1088", "7a7b0ffa4bcb9f8d439d7fd06b93e58b55ff6d17"},
            {"sys/bi2.bin", "8192", "dccc28639430b19f709cce690b3b4d75218fcca2"},
            {"sys/apploader.img", "214492", "b8bd771691abbd628bd7002f1fc5f08735713224"},
            {"sys/fst.bin", "1864", "acdebbbe555caa5b591caab765b87bd12710dc3e"},
            {"sys/main.dol", "5334144", "3818111dec7a376b3a2bff8fe23e55823a41aa41"},
            {"files/linkData.afs", "944601088", "3efcd76f081d889f898ba5f5e1dcf0a3400298f8"},
            {"files/linkData.alg", "48", "c2ee98e5dd0b3f7911f2dfda338cc8c158186380"},
            {"files/linkDt01.afs", "1454065664", "38b816f7dba1b56facfec98087bf3428585e2e81"},
            {"files/linkDt01.alg", "49", "b87719db3bdbadfca8f5cda863e52c97f2ce1ecf"},
            {"files/linkDt02.afs", "1879459840", "577ceffbdd064f54dfed11af58997dab68b5921e"},
            {"files/linkDt02.alg", "49", "301e3ac1cb2b32f133af552f9e659ede01ca4dc6"},
            {"files/opening.bnr", "511472", "05bd31a18d800a8065461f6530c2cb7c3aaf36f0"},
    };

    enum Verdict {
        ORIGINAL,     // checked, and the original disc's contents
        MODIFIED,     // checked and undamaged, but changed (a translation patch)
        READS,        // no hashes to check (NKit): every file read
        UNHASHED,     // changed without new hashes: damage can't be told from the change
        DAMAGED,
        CUT_SHORT,
        OTHER_GAME,
        UNREADABLE,
        CANCELLED,
    }

    static final class Result {
        Verdict verdict = Verdict.UNREADABLE;
        boolean folder;       // the unpacked game, not a game file read in place
        String kind = "";     // "RVZ (Zstandard, 128 KiB chunks)", "WBFS", ...
        String id = "";
        String file = "";     // the first damaged file ("files/linkDt01.afs")
        long fileOffset = -1;
        int percent = -1;     // how far into the game file that is
        String level = "";
        long imageSize, neededSize, blocks;
        /** Files with damage (the unpacked game: missing, empty or unreadable). */
        final List<String> damaged = new ArrayList<>();
        /** Files that differ from the original disc. */
        final List<String> changed = new ArrayList<>();
        String message = "";
        String patchName;     // the translation patch in use, or null
        String patchProblem;  // what is wrong with it, or null
        long seconds;
        final StringBuilder log = new StringBuilder();

        boolean imageProblem() {
            return verdict == Verdict.DAMAGED || verdict == Verdict.CUT_SHORT || verdict == Verdict.OTHER_GAME
                    || verdict == Verdict.UNREADABLE;
        }
    }

    interface Progress {
        /** False stops the check. Called on the checking thread. */
        boolean update(String phase, long done, long total, String file);
    }

    // --- the checks (any thread but the main one) ---------------------------------------------------

    /** The game file at `uri`, read in place. */
    static Result checkImage(Context context, Uri uri, Progress progress) {
        final Result r = new Result();
        try (ParcelFileDescriptor file = context.getContentResolver().openFileDescriptor(uri, "r")) {
            if (file == null) throw new IOException(Tr.t("Couldn't open that file."));
            final byte[] header = DiscImport.readHeader(file.getFd());
            r.id = new String(header, 0, 6, StandardCharsets.US_ASCII).trim();
            if (!GameInfo.ID.equals(r.id)) {
                r.verdict = Verdict.OTHER_GAME;
                r.log.append("id: ").append(r.id).append('\n');
                return r;
            }
            final String phase = Tr.t("Game file");
            final String text = DiscImport.verify(file.getFd(), (done, total, name) -> progress.update(phase, done, total, name));
            r.log.append(text);
            readReport(r, parse(text));
        } catch (java.io.FileNotFoundException | SecurityException e) {
            r.verdict = Verdict.UNREADABLE;
            r.message = Tr.t("The game file can't be opened: it was moved, renamed or deleted. Choose it again.");
            r.log.append("open: ").append(e).append('\n');
        } catch (IOException | RuntimeException e) {
            r.verdict = Verdict.UNREADABLE;
            r.message = e.getMessage() != null ? e.getMessage() : e.toString();
            r.log.append("error: ").append(e).append('\n');
        }
        return r;
    }

    static Map<String, String> parse(String text) {
        final Map<String, String> map = new LinkedHashMap<>();
        for (String line : text.split("\n")) {
            final int colon = line.indexOf(": ");
            if (colon > 0) map.put(line.substring(0, colon), line.substring(colon + 2).trim());
        }
        return map;
    }

    private static long number(Map<String, String> map, String key, long fallback) {
        try {
            return Long.parseLong(map.get(key));
        } catch (RuntimeException e) {
            return fallback;
        }
    }

    private static void readReport(Result r, Map<String, String> map) {
        r.kind = map.getOrDefault("kind", "");
        r.level = map.getOrDefault("level", "");
        r.file = map.getOrDefault("file", "");
        r.fileOffset = number(map, "file offset", -1);
        r.imageSize = number(map, "image size", 0);
        r.neededSize = number(map, "needed size", 0);
        r.blocks = number(map, "blocks", 0);
        r.message = map.getOrDefault("message", "");
        final long at = number(map, "image offset", -1);
        if (at >= 0 && r.imageSize > 0 && at <= r.imageSize) r.percent = (int) (at * 100 / r.imageSize);
        final String damaged = map.get("damaged files");
        if (damaged != null) for (String name : damaged.split(", ")) if (!name.isEmpty()) r.damaged.add(name);
        // Which files differ from the original disc by size (the hash check says whether all of it is original).
        for (String[] original : ORIGINAL_FILES) {
            final long size = number(map, "size " + original[0], -1);
            if (size != Long.parseLong(original[1])) r.changed.add(original[0]);
        }
        final boolean hashed = "checked".equals(map.get("hashes"));
        switch (map.getOrDefault("status", "")) {
            case "intact":
                r.verdict = !hashed ? Verdict.READS : ORIGINAL_H3.equals(map.get("h3")) ? Verdict.ORIGINAL : Verdict.MODIFIED;
                if (r.verdict == Verdict.ORIGINAL) r.changed.clear();
                break;
            case "damaged": r.verdict = Verdict.DAMAGED; break;
            case "cut_short": r.verdict = Verdict.CUT_SHORT; break;
            case "modified_unhashed": r.verdict = Verdict.UNHASHED; break;
            case "cancelled": r.verdict = Verdict.CANCELLED; break;
            default: r.verdict = Verdict.UNREADABLE; break;
        }
    }

    /** The unpacked game (Extract): every listed file there, whole and readable; original or changed. */
    static Result checkFolder(Context context, Progress progress) {
        final Result r = new Result();
        r.folder = true;
        r.kind = "unpacked game";
        final File root = AppFiles.gameDir(context);
        final Map<String, String[]> originals = new HashMap<>();
        for (String[] original : ORIGINAL_FILES) originals.put(original[0], original);
        // The disc's files: sys/ as the app writes it, then what the folder's own file table lists.
        final LinkedHashMap<String, Long> listed = new LinkedHashMap<>();
        listed.put("sys/boot.bin", 0x440L);
        listed.put("sys/bi2.bin", 0x2000L);
        listed.put("sys/apploader.img", -1L);
        listed.put("sys/fst.bin", -1L);
        listed.put("sys/main.dol", -1L);
        try {
            readFileTable(new File(root, "sys/fst.bin"), listed);
        } catch (IOException e) {
            r.damaged.add("sys/fst.bin");
            r.log.append("sys/fst.bin: ").append(e.getMessage()).append('\n');
        }
        long total = 0;
        for (String path : listed.keySet()) total += Math.max(0, new File(root, path).length());
        final MessageDigest sha;
        try {
            sha = MessageDigest.getInstance("SHA-1");
        } catch (NoSuchAlgorithmException e) {
            r.message = e.toString();
            return r;
        }
        final byte[] buffer = new byte[1 << 20];
        final String phase = Tr.t("Game files");
        long done = 0;
        for (Map.Entry<String, Long> entry : listed.entrySet()) {
            final String path = entry.getKey();
            final long size = entry.getValue();
            final File file = new File(root, path);
            if (!file.isFile()) {
                note(r, path, "missing");
                continue;
            }
            final long length = file.length();
            if (length == 0 && size != 0) {
                note(r, path, "empty");
                continue;
            }
            if (size >= 0 && length != size) {
                r.changed.add(path);
                r.log.append(path).append(": ").append(length).append(" bytes, listed ").append(size).append('\n');
            }
            sha.reset();
            long read = 0;
            try (InputStream in = new FileInputStream(file)) {
                for (int n; (n = in.read(buffer)) > 0; ) {
                    sha.update(buffer, 0, n);
                    read += n;
                    done += n;
                    if (!progress.update(phase, done, total, path)) {
                        r.verdict = Verdict.CANCELLED;
                        return r;
                    }
                }
            } catch (IOException e) {
                note(r, path, "can't be read at " + read + ": " + e.getMessage());
                continue;
            }
            if (read != length) {
                note(r, path, "read " + read + " of " + length + " bytes");
                continue;
            }
            final String[] original = originals.get(path);
            final String digest = hex(sha.digest());
            r.log.append("file ").append(path).append(": ").append(length).append(' ').append(digest).append('\n');
            if ((original == null || !original[2].equals(digest)) && !r.changed.contains(path)) r.changed.add(path);
        }
        for (String[] original : ORIGINAL_FILES) {
            if (!listed.containsKey(original[0]) && !r.changed.contains(original[0])) r.changed.add(original[0]);
        }
        r.blocks = listed.size();
        if (!r.damaged.isEmpty()) {
            r.verdict = Verdict.DAMAGED;
            r.file = r.damaged.get(0);
        } else {
            r.verdict = r.changed.isEmpty() ? Verdict.ORIGINAL : Verdict.MODIFIED;
        }
        return r;
    }

    private static void note(Result r, String path, String why) {
        r.damaged.add(path);
        r.log.append(path).append(": ").append(why).append('\n');
    }

    /** The files a Wii file table (sys/fst.bin) lists, as "files/..." paths with their sizes, into `out`. */
    static void readFileTable(File file, Map<String, Long> out) throws IOException {
        final long length = file.length();
        if (!file.isFile() || length < 12 || length > (16 << 20)) throw new IOException("missing or not a file table");
        final byte[] fst = new byte[(int) length];
        try (InputStream in = new FileInputStream(file)) {
            if (AppFiles.readFully(in, fst) != fst.length) throw new IOException("short");
        }
        final int count = be32(fst, 8);
        if (count <= 0 || count > fst.length / 12) throw new IOException("bad entry count");
        final int names = count * 12;
        final ArrayDeque<String> folders = new ArrayDeque<>();
        final ArrayDeque<Integer> ends = new ArrayDeque<>();
        folders.push("files/");
        ends.push(count);
        for (int i = 1; i < count; ++i) {
            while (i >= ends.peek()) {
                if (ends.size() == 1) throw new IOException("bad folder");
                ends.pop();
                folders.pop();
            }
            final int e = i * 12;
            int at = names + (be32(fst, e) & 0xFFFFFF);
            if (at >= fst.length) throw new IOException("bad name");
            final int start = at;
            while (at < fst.length && fst[at] != 0) at++;
            final String name = new String(fst, start, at - start, StandardCharsets.US_ASCII);
            if (name.isEmpty() || name.contains("/") || name.equals("..")) throw new IOException("bad name");
            if (fst[e] != 0) {
                final int end = be32(fst, e + 8);
                if (end <= i || end > ends.peek()) throw new IOException("bad folder");
                folders.push(folders.peek() + name + "/");
                ends.push(end);
            } else {
                out.put(folders.peek() + name, be32(fst, e + 8) & 0xFFFFFFFFL);
            }
        }
    }

    private static int be32(byte[] b, int at) {
        return (b[at] & 0xFF) << 24 | (b[at + 1] & 0xFF) << 16 | (b[at + 2] & 0xFF) << 8 | (b[at + 3] & 0xFF);
    }

    private static String hex(byte[] bytes) {
        final StringBuilder out = new StringBuilder();
        for (byte b : bytes) out.append(String.format(Locale.ROOT, "%02x", b & 0xFF));
        return out.toString();
    }

    /** The translation patch in use: all its files there, their bytes adding up, every one readable. */
    static void checkPatch(Context context, Result r, Progress progress) {
        final String id = new AppSettings(context).activePatch();
        if (id == null || id.isEmpty()) return;
        final GamePatch.Info info = GamePatch.installed(context, id);
        if (info == null) {
            r.patchName = GamePatch.defaultName(id);
            r.patchProblem = Tr.t("It isn't installed completely, so the game plays without it.");
            r.log.append("patch ").append(id).append(": not installed whole\n");
            return;
        }
        r.patchName = GamePatch.label(info);
        final File dir = GamePatch.overlay(context, id);
        final File[] files = dir != null ? dir.listFiles() : null;
        if (files == null) {
            r.patchProblem = Tr.t("Its folder is missing.");
            return;
        }
        final int count = files.length;
        final long bytes = AppFiles.folderSize(dir);
        r.log.append("patch ").append(r.patchName).append(": ").append(count).append(" files, ").append(bytes)
                .append(" bytes (installed ").append(info.files).append(", ").append(info.bytes).append(")\n");
        if (count < info.files) {
            r.patchProblem = String.format(Locale.ROOT, Tr.t("%d of its %d files are missing."), info.files - count, info.files);
            return;
        }
        if (info.bytes > 0 && bytes != info.bytes) {
            r.patchProblem = Tr.t("Its files aren't the size they were installed at.");
            return;
        }
        final byte[] buffer = new byte[1 << 20];
        final String phase = Tr.t("Translation patch");
        long done = 0;
        for (File file : files) {
            if (!file.isFile()) continue;
            try (InputStream in = new FileInputStream(file)) {
                for (int n; (n = in.read(buffer)) > 0; ) {
                    done += n;
                    if (!progress.update(phase, done, bytes, file.getName())) return;
                }
            } catch (IOException e) {
                r.patchProblem = String.format(Tr.t("%s can't be read."), file.getName());
                r.log.append("patch file ").append(file.getName()).append(": ").append(e).append('\n');
                return;
            }
        }
    }

    // --- running it from the start screen -----------------------------------------------------------

    private static volatile boolean running;

    /** Verify Game File on the start screen: `image` (a file chosen but not loaded), or the game in use (null). */
    static void start(LauncherActivity activity, Uri image) {
        if (running || activity.importing) return;
        if (image == null && !AppFiles.hasGameData(activity)) {
            activity.message(Tr.t("Verify Game File"), Tr.t("Choose your game file first."), null);
            return;
        }
        if (activity.gameProcess() != 0) {
            // The game reads the same file: it is ended first (asked), as Reset and Clear does.
            new Sheet(activity, Tr.t("End the game first?"), Tr.t("The check reads the whole game file, and the "
                    + "game in the background is using it. Progress since your last save is lost."))
                    .action(Tr.t("End Game"), null, true, true, () -> {
                        activity.endGame();
                        run(activity, image);
                    })
                    .action(Tr.t("Cancel"), null, false, false, null)
                    .show();
            return;
        }
        run(activity, image);
    }

    private static void run(LauncherActivity activity, Uri image) {
        running = true;
        final Uri source = image != null ? image : AppFiles.gameSource(activity);
        final ProgressBar bar = activity.progressBar();
        bar.setIndeterminate(true);
        final TextView label = Look.text(activity, Tr.t("Opening the game file…"), 14, Look.TEXT2);
        final AtomicBoolean cancel = new AtomicBoolean();
        final Sheet sheet = new Sheet(activity, Tr.t("Verify Game File"), Tr.t("Reads the whole game (about 4 GB), "
                + "which takes a few minutes. Keep the app open."))
                .view(activity.progressBox(bar, label))
                .cancelable(false);
        sheet.actionStay(Tr.t("Cancel"), true, name -> {
            cancel.set(true);
            name.setText(Tr.t("Stopping…"));
            label.setText(Tr.t("Stopping…"));
        });
        sheet.show();
        activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        final Context app = activity.getApplicationContext();
        final long[] shown = {0};
        final Progress progress = (phase, done, total, file) -> {
            final long now = SystemClock.uptimeMillis();
            if (now - shown[0] >= 200) {
                shown[0] = now;
                final int permille = total > 0 ? (int) Math.min(1000, done * 1000 / total) : 0;
                activity.runOnUiThread(() -> {
                    if (cancel.get()) return;
                    bar.setIndeterminate(total <= 0);
                    bar.setProgress(permille);
                    label.setText(phase + " · " + permille / 10 + "%" + (file == null || file.isEmpty() ? ""
                            : " · " + shortName(file)));
                });
            }
            return !cancel.get();
        };
        new Thread(() -> {
            final long start = SystemClock.elapsedRealtime();
            Result result;
            try {
                result = source != null ? checkImage(app, source, progress) : checkFolder(app, progress);
                if (image == null && !cancel.get() && result.verdict != Verdict.CANCELLED) checkPatch(app, result, progress);
            } catch (RuntimeException | Error e) {
                // Any Error too: the sheet must not stay up with no thread behind it.
                result = new Result();
                result.message = e.toString();
            }
            if (cancel.get()) result.verdict = Verdict.CANCELLED;
            result.seconds = (SystemClock.elapsedRealtime() - start) / 1000;
            final Result done = result;
            if (done.verdict != Verdict.CANCELLED) record(app, done, source, image == null);
            activity.runOnUiThread(() -> {
                running = false;
                activity.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                if (activity.isFinishing() || activity.isDestroyed()) return;
                sheet.dismiss();
                activity.refresh();
                if (done.verdict != Verdict.CANCELLED) showResult(activity, done, image);
            });
        }, "game-check").start();
    }

    // --- the result -----------------------------------------------------------------------------------

    /** "linkDt01.afs" for "files/linkDt01.afs". */
    static String shortName(String path) {
        final int slash = path.lastIndexOf('/');
        return slash >= 0 ? path.substring(slash + 1) : path;
    }

    private static String names(List<String> paths) {
        final StringBuilder out = new StringBuilder();
        for (int i = 0; i < paths.size() && i < 6; ++i) out.append(i > 0 ? ", " : "").append(shortName(paths.get(i)));
        if (paths.size() > 6) out.append(String.format(Locale.ROOT, Tr.t(" and %d more"), paths.size() - 6));
        return out.toString();
    }

    private static String size(long bytes) {
        if (bytes >= 1 << 20) return String.format(Locale.ROOT, "%.1f MB", bytes / 1048576.0);
        return String.format(Locale.ROOT, "%d KB", bytes >> 10);
    }

    /** What went wrong at the damage, in the player's words. */
    private static String levelWords(String level) {
        switch (level) {
            case "data":
            case "H3": return Tr.t("its data doesn't match the disc's checksums");
            case "H1":
            case "H2": return Tr.t("the disc's checksums there are damaged");
            case "zeros": return Tr.t("that part is empty (only zeros)");
            case "read": return Tr.t("it can't be read");
            case "missing": return Tr.t("it is missing: the file ends before it");
            case "outside": return Tr.t("it lies past the end of the disc's data");
            default: return Tr.t("it is damaged");
        }
    }

    static String title(Result r) {
        switch (r.verdict) {
            case ORIGINAL:
            case MODIFIED: return Tr.t("Your game file is good");
            case READS: return Tr.t("Your game file reads fine");
            case UNHASHED: return Tr.t("Changed without new checksums");
            case DAMAGED: return r.folder ? Tr.t("Your unpacked game is damaged") : Tr.t("Your game file is damaged");
            case CUT_SHORT: return Tr.t("Your game file is incomplete");
            case OTHER_GAME: return Tr.t("That is another game");
            default: return Tr.t("The game file can't be read");
        }
    }

    static String summary(Result r) {
        switch (r.verdict) {
            case ORIGINAL:
                return r.folder ? Tr.t("Every file of the unpacked game is the original disc's (RBSJ08) and reads "
                        + "without errors.")
                        : Tr.t("It is the original disc (RBSJ08), unchanged: every part of the game was checked and "
                        + "is undamaged.");
            case MODIFIED:
                return r.folder ? Tr.t("Every file is there and reads without errors. Some differ from the original "
                        + "disc, for example from a translation patch: that is fine.")
                        : Tr.t("Every part of the game was checked and is undamaged. It isn't the original disc but a "
                        + "changed one, for example with a translation patch: that is fine.");
            case READS:
                return String.format(Tr.t("Every file of the game was read without errors. This kind of game file "
                        + "(%s) keeps no checksums, so damage that still reads can't be found: if the game stops or "
                        + "freezes, make the file again."), r.kind);
            case UNHASHED:
                return Tr.t("Many parts of the game file differ from its checksums, and nothing else is wrong. Some "
                        + "patch tools change a game this way, and then damage can't be told apart from the changes. "
                        + "If the game runs normally, the file is fine; if it stops or freezes, get the file again.");
            case DAMAGED: {
                if (r.folder) {
                    return String.format(Tr.t("These files are missing, empty or can't be read: %s."), names(r.damaged))
                            + "\n\n" + Tr.t("Full storage or a cleaner app can do this. Choose your ISO or RVZ "
                            + "again to unpack the game anew.");
                }
                final StringBuilder text = new StringBuilder();
                if (!r.file.isEmpty()) {
                    text.append(String.format(Locale.ROOT, Tr.t("%1$s is damaged %2$s into it: %3$s."),
                            shortName(r.file), size(Math.max(0, r.fileOffset)), levelWords(r.level)));
                } else {
                    text.append(Tr.t("Part of the game file is damaged:")).append(' ').append(levelWords(r.level)).append('.');
                }
                if (r.percent >= 0) text.append(' ').append(String.format(Locale.ROOT, Tr.t("It is at %d%% of the file."), r.percent));
                if (r.damaged.size() > 1) text.append(' ').append(Tr.t("Damaged:")).append(' ').append(names(r.damaged)).append('.');
                return text.append("\n\n").append(DamagedFile.imageAdvice()).toString();
            }
            case CUT_SHORT: {
                final StringBuilder text = new StringBuilder();
                if (r.imageSize > 0 && r.neededSize > r.imageSize) {
                    text.append(String.format(Locale.ROOT, Tr.t("It ends too early: it is %1$.2f GB, and the game "
                            + "needs at least %2$.2f GB of it."), r.imageSize / 1e9, r.neededSize / 1e9));
                } else {
                    text.append(Tr.t("It ends too early."));
                }
                if (!r.file.isEmpty()) text.append(' ').append(String.format(Tr.t("The missing part starts in %s."), shortName(r.file)));
                text.append(' ').append(Tr.t("If it is still downloading or copying, wait for it to finish; "
                        + "otherwise download or copy it again."));
                if (r.kind.startsWith("WBFS")) {
                    text.append(' ').append(Tr.t("A WBFS split into parts (.wbf1 files next to it) must be joined "
                            + "into one file first (Wii Backup Manager)."));
                }
                return text.toString();
            }
            case OTHER_GAME:
                return String.format(Tr.t("That is %s, not Sengoku Basara 2 Heroes (RBSJ08). Choose your copy of "
                        + "the Japanese disc."), r.id.isEmpty() ? "?" : r.id);
            default:
                return DamagedFile.explain(r.message.isEmpty() ? Tr.t("The check couldn't finish.") : r.message);
        }
    }

    private static void showResult(LauncherActivity activity, Result r, Uri image) {
        final Sheet sheet = new Sheet(activity, title(r), summary(r));
        if (!r.changed.isEmpty() && (r.verdict == Verdict.MODIFIED || r.verdict == Verdict.READS
                || r.verdict == Verdict.UNHASHED)) {
            sheet.note(Tr.t("Different from the original disc: ") + names(r.changed));
        }
        if (r.patchProblem != null) {
            sheet.warning(Tr.t("The translation patch is damaged"), r.patchName + ": " + r.patchProblem + " "
                    + Tr.t("Install it again in Manage Patches."));
        } else if (r.patchName != null) {
            sheet.note(Tr.t("Translation patch: ") + r.patchName + Tr.t(" · its files read fine"));
        }
        sheet.note(checkedLine(r));
        final boolean bad = r.imageProblem();
        if (bad) {
            sheet.action(Tr.t("Choose Game File"), r.folder ? Tr.t("Your ISO or RVZ, to unpack the game again")
                            : Tr.t("A good copy of your ISO, RVZ or WBFS"), true, false, activity::pickDisc);
        }
        if (r.patchProblem != null) {
            sheet.action(Tr.t("Reinstall Patch"), Tr.t("Manage Patches: install it again"), !bad, false,
                    activity::openPatches);
        }
        if ((bad || r.patchProblem != null || r.verdict == Verdict.UNHASHED) && AppFiles.hasFileAccess(activity)) {
            sheet.action(Tr.t("Share Log"), null, false, false, () -> LogShare.show(activity));
        }
        sheet.action(bad || r.patchProblem != null ? Tr.t("Close") : Tr.t("OK"), null, !bad && r.patchProblem == null,
                false, null);
        sheet.show();
    }

    /** "Checked: RVZ (Zstandard, 128 KiB chunks), 134963 blocks, 1 min 43 s. In the log (Share Log)." */
    private static String checkedLine(Result r) {
        final StringBuilder line = new StringBuilder(Tr.t("Checked: "));
        line.append(r.folder ? Tr.t("the unpacked game") : r.kind.isEmpty() ? Tr.t("the game file") : r.kind);
        if (r.blocks > 0) {
            line.append(", ").append(r.blocks).append(r.folder ? Tr.t(" files") : Tr.t(" blocks"));
        }
        line.append(", ").append(r.seconds >= 60 ? r.seconds / 60 + " min " + r.seconds % 60 + " s" : r.seconds + " s");
        return line.append(". ").append(Tr.t("The result is in the log (Share Log).")).toString();
    }

    // --- the log and the last result ----------------------------------------------------------------------

    /** The latest check's report, in the app's files: Share Log puts it in the zip. */
    static File logFile(Context context) { return new File(context.getFilesDir(), "verify_game.txt"); }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("game_check", Context.MODE_PRIVATE);
    }

    /** What the last result belongs to: Read mode's file, or the unpacked game as it was unpacked. */
    private static String sourceKey(Context context) {
        final Uri source = AppFiles.gameSource(context);
        if (source != null) return source.toString();
        return "folder:" + new File(AppFiles.gameDir(context), "sys/fst.bin").lastModified();
    }

    private static void record(Context context, Result r, Uri source, boolean inUse) {
        final String stamp = new java.text.SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).format(new java.util.Date());
        final StringBuilder text = new StringBuilder("Verify Game File ").append(stamp).append('\n')
                .append("app: ").append(BuildConfig.VERSION_NAME).append('\n')
                .append("source: ").append(source != null ? source.toString() : AppFiles.gameDir(context).getPath())
                .append(inUse ? "" : " (chosen, not in use)").append('\n')
                .append("verdict: ").append(r.verdict.name().toLowerCase(Locale.ROOT)).append('\n')
                .append("seconds: ").append(r.seconds).append('\n');
        if (r.patchName != null) {
            text.append("patch: ").append(r.patchName).append(r.patchProblem != null ? ": " + r.patchProblem : ": ok").append('\n');
        }
        if (!r.changed.isEmpty()) text.append("changed: ").append(String.join(", ", r.changed)).append('\n');
        text.append(r.log);
        android.util.Log.i("Basara", text.toString());
        try (FileOutputStream out = new FileOutputStream(logFile(context))) {
            out.write(text.toString().getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            android.util.Log.w("Basara", "verify_game.txt", e);
        }
        if (inUse) {
            prefs(context).edit().putString("source", sourceKey(context)).putString("verdict", r.verdict.name())
                    .putString("file", r.file).putBoolean("patch_problem", r.patchProblem != null)
                    .putLong("time", System.currentTimeMillis()).apply();
        }
    }

    /** The last check of the game in use, in one line for the start screen; null when it hasn't been checked. */
    static String lastLine(Context context) {
        final SharedPreferences p = prefs(context);
        if (!sourceKey(context).equals(p.getString("source", null))) return null;
        Verdict verdict;
        try {
            verdict = Verdict.valueOf(p.getString("verdict", ""));
        } catch (IllegalArgumentException e) {
            return null;
        }
        String line;
        switch (verdict) {
            case ORIGINAL: line = Tr.t("Good: the original disc"); break;
            case MODIFIED: line = Tr.t("Good: undamaged, changed (a patch)"); break;
            case READS: line = Tr.t("Reads fine (no checksums)"); break;
            case UNHASHED: line = Tr.t("Changed: can't be checked"); break;
            case DAMAGED: {
                final String file = p.getString("file", "");
                line = Tr.t("Damaged") + (file.isEmpty() ? "" : ": " + shortName(file));
                break;
            }
            case CUT_SHORT: line = Tr.t("Incomplete"); break;
            case OTHER_GAME: line = Tr.t("Another game"); break;
            default: line = Tr.t("Can't be read"); break;
        }
        if (p.getBoolean("patch_problem", false)) line += " · " + Tr.t("patch damaged");
        final String day = new java.text.SimpleDateFormat("d MMM", Locale.getDefault()).format(new java.util.Date(p.getLong("time", 0)));
        return line + " · " + day;
    }

    /** Whether the last check of the game in use found a problem (the start screen's line in red). */
    static boolean lastFoundProblem(Context context) {
        final SharedPreferences p = prefs(context);
        if (!sourceKey(context).equals(p.getString("source", null))) return false;
        final String verdict = p.getString("verdict", "");
        return p.getBoolean("patch_problem", false) || verdict.equals("DAMAGED") || verdict.equals("CUT_SHORT")
                || verdict.equals("OTHER_GAME") || verdict.equals("UNREADABLE");
    }

    /** For device.txt: the last check, or "not run". */
    static String logLine(Context context) {
        final File file = logFile(context);
        if (!file.isFile()) return "not run";
        final String text = AppFiles.readText(file);
        final String stamp = text.startsWith("Verify Game File ") ? text.substring(17, Math.min(text.length(), 36)) : "";
        final Map<String, String> map = parse(text);
        return map.getOrDefault("verdict", "?") + (stamp.isEmpty() ? "" : " (" + stamp.trim() + ")");
    }
}
