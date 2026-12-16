package com.shiinobu.basara;

import android.content.Context;
import android.net.Uri;
import android.os.ParcelFileDescriptor;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.DataInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

/**
 * The Indonesian translation's Wii patches, installed the way Utage's launcher installs its own: the files
 * the translation changes are made from the player's own game (the ISO/RVZ in Read mode, or the unpacked
 * folder) and written into a folder of their own, AppFiles.patchDir/<id>/files, which the runtime lays over
 * the game from the next start (Config.toml overlay_roots, AppFiles.writeConfig). The game file isn't
 * changed, each patch keeps its folder, and No Patch is the original Japanese game again at once.
 *
 * The patch is the release's own file for Dolphin (basara2_wii_id_v<version>.patch on the translation's
 * GitHub releases, made by make_wii_patch.py, applied to an ISO by patch_wii.py), so nothing new has to be
 * published for the app. Format BSR2WII2, little-endian: "BSR2WII2", u32 + the manifest JSON (format 2,
 * game, version, files, dol, afs, whole, stream; an update also src and from), u32 + the new TMD and u32 +
 * the H3 table (both only for an ISO, skipped here), then one zlib stream of every payload in the manifest's
 * "stream" order: the main.dol ranges, then per archive its new entries in entry order, then whole files.
 * <ul>
 * <li>An archive (linkData.afs, linkDt01.afs) is rebuilt as patch_wii.py's afs_rebuilt does: the entries
 * back to back from the first one's offset, 0x800 aligned, then the name table. The disc's archives are laid
 * out that way already, so one the patch lists without new entries (Deskripsi Item's linkDt01.afs, 1.4 GB)
 * would come out as the disc's own and is left to the disc.</li>
 * <li>main.dol's ranges are read past: the runtime's code and data are built from the original main.dol,
 * which is never read from the disc. They hold the save's name in the Wii Menu's data list, not used here.</li>
 * </ul>
 * An update (basara2_wii_id_v<from>_to_v<version>.patch) is made against the release before it: it goes
 * over that version alone, reads the archives it rebuilds from the installed patch, and keeps the others.
 * An install that stops (cancelled, app closed) carries on where it was: the files it finished for the same
 * version (installing.json) are kept, the payload stream inflated past them.
 */
final class GamePatch {
    static final String FULL = "full", DESC = "desc";
    private static final String MAGIC = "BSR2WII2";
    private static final String MARKER = "patch.json";
    /** Written before an update starts, with the version it goes over: patch.json is gone until it ends. */
    private static final String UPDATING = "updating.txt";
    /** The files an install finished, for the same install started again. */
    private static final String INSTALLING = "installing.json";
    private static final int AFS_ALIGN = 0x800;
    private static final int CHUNK = 4 << 20;

    /** What a .patch (or an installed patch's patch.json) says about itself. */
    static final class Info {
        String id, name, version, description = "";
        int files;           // the files it writes into the game
        long bytes;          // installed: the game data in its folder
        File file;           // the .patch, when read from one
        JSONObject manifest; // read from a .patch: what to write
        long payloadStart;   // where its zlib stream starts
        String updateFrom;   // an update: the version it goes over; null for a whole patch
        /** An update: the sizes of the files it was made against (the version before), as patch_wii.py checks. */
        final Map<String, Long> src = new LinkedHashMap<>();
    }

    interface Progress {
        void update(long done, long total, int files, int totalFiles);
    }

    private GamePatch() {}

    /** The name the launcher lists patch `id` under when its file names none. */
    static String defaultName(String id) {
        if (FULL.equals(id)) return "Full Patch Indo";
        if (DESC.equals(id)) return Tr.t("Item Descriptions Only");
        return id;
    }

    static String defaultDescription(String id) {
        if (FULL.equals(id)) return Tr.t("The whole game in Indonesian: menus, story, dialogue, items, pictures and videos.");
        if (DESC.equals(id)) {
            return Tr.t("Only the item descriptions are in Indonesian (weapons, armour and accessories); "
                    + "the rest of the game stays Japanese.");
        }
        return "";
    }

    /** The header of the .patch at `file`; thrown when it isn't a patch for this game. */
    static Info read(File file) throws IOException {
        final Info info;
        long start;
        try (DataInputStream in = new DataInputStream(new BufferedInputStream(new FileInputStream(file), 1 << 16))) {
            final byte[] magic = new byte[8];
            in.readFully(magic);
            final String kind = new String(magic, StandardCharsets.US_ASCII);
            // The translation's releases page has the PS2 patches beside the Wii ones (BSR2IDP2, make_patch.py),
            // and Utage's app takes .patch files of its own (SB3UPAT1): say which file is which.
            if (kind.startsWith("BSR2IDP")) {
                throw new IOException(Tr.t("This is the translation patch for the PS2 version. This app needs the Wii "
                        + "patch (basara2_wii_id_….patch)."));
            }
            if (kind.startsWith("SB3UPAT")) throw new IOException(Tr.t("This is a patch for Sengoku Basara 3 Utage."));
            if (!MAGIC.equals(kind)) throw new IOException(Tr.t("Not a patch for Sengoku Basara 2 Heroes."));
            final int length = le32(in);
            if (length <= 0 || length > (16 << 20)) throw new IOException(Tr.t("The patch is damaged."));
            final byte[] header = new byte[length];
            in.readFully(header);
            start = 8 + 4 + (long) length;
            for (int i = 0; i < 2; ++i) {  // the new TMD and the H3 table, for an ISO
                final int skip = le32(in);
                if (skip < 0 || skip > (1 << 20)) throw new IOException(Tr.t("The patch is damaged."));
                in.readFully(new byte[skip]);
                start += 4 + skip;
            }
            info = parse(new String(header, StandardCharsets.UTF_8), file.getName());
        } catch (EOFException e) {
            throw new IOException(Tr.t("The patch is incomplete. Download it again."));
        }
        if (file.length() <= start) throw new IOException(Tr.t("The patch is incomplete. Download it again."));
        info.file = file;
        info.payloadStart = start;
        return info;
    }

    private static Info parse(String json, String fileName) throws IOException {
        try {
            final JSONObject o = new JSONObject(json);
            if (o.optInt("format") != 2) throw new IOException(Tr.t("This patch needs a newer version of the app."));
            if (!"RBSJ08".equals(o.optString("game"))) throw new IOException(Tr.t("Not a patch for Sengoku Basara 2 Heroes."));
            final Info info = new Info();
            info.manifest = o;
            final String raw = o.optString("version", "");
            info.version = version(raw);
            info.id = id(o, raw, fileName);
            info.name = o.optString("name", defaultName(info.id));
            info.description = o.optString("description", defaultDescription(info.id));
            final JSONObject src = o.optJSONObject("src");
            if (src != null && src.length() > 0) {
                for (Iterator<String> names = src.keys(); names.hasNext(); ) {
                    final String name = names.next();
                    info.src.put(name, src.getLong(name));
                }
                info.updateFrom = version(o.optString("from", "?"));
            }
            final JSONArray stream = o.getJSONArray("stream");
            for (int i = 0; i < stream.length(); ++i) {
                if (!"dol".equals(stream.getJSONArray(i).getString(0))) ++info.files;
            }
            return info;
        } catch (JSONException e) {
            throw new IOException(Tr.t("The patch is damaged."));
        }
    }

    /** "0.99.1" of "0.99.1" or "0.99.1 Deskripsi Item" (the Deskripsi Item patch's), as the releases' tags name it. */
    private static String version(String raw) {
        final Matcher m = Pattern.compile("^v?([0-9][0-9.]*[0-9]|[0-9])").matcher(raw.trim());
        return m.find() ? m.group(1) : raw.trim();
    }

    /**
     * Which patch a file is: the manifest's "id" when a later release names it, else from the version and
     * the file name, which the Deskripsi Item patch has in both (basara2_wii_id_v0.99.1_deskripsi_item.patch,
     * "0.99.1 Deskripsi Item"); every other one is the full translation.
     */
    private static String id(JSONObject manifest, String version, String fileName) {
        final String named = manifest.optString("id", "");
        if (named.matches("[a-z0-9_-]{1,32}")) return named;
        final String words = (version + " " + fileName).toLowerCase(Locale.ROOT);
        return words.contains("deskripsi") || words.contains("desc") ? DESC : FULL;
    }

    /** AppFiles.patchDir/<id>, where patch `id` is installed, or null for an id no patch can have. */
    static File root(Context context, String id) {
        return id != null && id.matches("[a-z0-9_-]{1,32}") ? new File(AppFiles.patchDir(context), id) : null;
    }

    /** The game files patch `id` lays over the disc's (its files/), when it is installed; else null. */
    static File overlay(Context context, String id) {
        if (id == null || id.isEmpty() || installed(context, id) == null) return null;
        return new File(root(context, id), "files");
    }

    /** The patch installed as `id` (whole: its marker is written last), or null. */
    static Info installed(Context context, String id) {
        final File root = root(context, id);
        if (root == null) return null;
        final File marker = new File(root, MARKER);
        if (!marker.isFile() || !new File(root, "files").isDirectory()) return null;
        try {
            final JSONObject o = new JSONObject(AppFiles.readText(marker));
            final Info info = new Info();
            info.id = id;
            info.name = o.optString("name", defaultName(id));
            info.version = o.optString("version", "");
            info.description = o.optString("description", defaultDescription(id));
            info.files = o.optInt("files");
            info.bytes = o.optLong("bytes");
            return info;
        } catch (JSONException | RuntimeException e) {
            return null;
        }
    }

    /**
     * The version of patch `id` an update can go over: the installed one, or the one an update that stopped
     * half way was going over (its patch.json is gone until it ends, so it can be carried on). Null: neither.
     */
    static String updateBase(Context context, String id) {
        final Info installed = installed(context, id);
        if (installed != null) return installed.version;
        final File root = root(context, id);
        if (root == null) return null;
        final String base = AppFiles.readText(new File(root, UPDATING)).trim();
        return base.isEmpty() ? null : base;
    }

    /** For the log: the patch played, "none", or the id and why it isn't used. */
    static String logName(Context context, String id) {
        if (id == null || id.isEmpty()) return "none";
        final Info info = installed(context, id);
        return info == null ? id + " (not installed)" : info.name + (info.version.isEmpty() ? "" : " " + info.version);
    }

    /** "Full Patch Indo v0.99.1". */
    static String label(Info info) {
        return info.name + (info.version == null || info.version.isEmpty() ? "" : " v" + info.version);
    }

    /** Every installed patch, by folder name. */
    static List<Info> installedAll(Context context) {
        final List<Info> all = new ArrayList<>();
        final File[] roots = AppFiles.patchDir(context).listFiles(File::isDirectory);
        if (roots == null) return all;
        Arrays.sort(roots);
        for (File root : roots) {
            final Info info = installed(context, root.getName());
            if (info != null) all.add(info);
        }
        return all;
    }

    /** Patch `id`'s folder and everything in it: a few files, the archives among them up to 1.5 GB. */
    static void remove(Context context, String id) {
        final File root = root(context, id);
        if (root != null) AppFiles.deleteRecursively(root);
    }

    // --- installing --------------------------------------------------------------------------------

    /** One payload of the stream and the file it makes. */
    private static final class Item {
        String kind, name;
        long payload;      // the stream's bytes for it
        long size;         // the file it writes
        boolean write;     // false: nothing to write (main.dol, an archive without new entries) or done before
        boolean finished;  // written by an earlier try of the same install
        Afs afs;
    }

    /** An archive's table on the disc (or the installed patch, for an update) and its new layout. */
    private static final class Afs {
        byte[] head;                     // "AFS\0" and the entry count
        long[] offsets, sizes, newOffsets, newSizes;
        long nameTableOffset, nameTableSize, end;
        final TreeMap<Integer, Long> replaced = new TreeMap<>();  // entry -> new size
        long payload;

        long total() { return end + nameTableSize; }

        /** False: no new entries and the layout it already has, so rebuilt it would be the source again. */
        boolean changed() {
            return !replaced.isEmpty() || end != nameTableOffset || !Arrays.equals(offsets, newOffsets);
        }
    }

    /**
     * Installs `info` (read from its .patch) over the player's game. Thrown with what went wrong (in the
     * player's language); returns normally when done, or early when `cancel` was set (the files finished so
     * far stay for the next try). Off the UI thread.
     */
    static void install(Context context, Info info, Progress progress, AtomicBoolean cancel) throws IOException {
        final File root = root(context, info.id);
        if (root == null || info.manifest == null) throw new IOException(Tr.t("The patch is damaged."));
        if (!AppFiles.gameReady(context)) throw new IOException(Tr.t("Choose your game file first."));
        final boolean update = info.updateFrom != null;
        final String wrongBase = String.format(Tr.t("This is an update from %1$s %2$s only. Install the whole patch "
                + "instead."), info.name, info.updateFrom);
        if (update && !info.updateFrom.equals(updateBase(context, info.id))) throw new IOException(wrongBase);
        final File files = new File(root, "files");
        //noinspection ResultOfMethodCallIgnored
        files.mkdirs();
        if (!files.isDirectory()) throw new IOException(Tr.t("Couldn't write ") + files);
        final String run = info.version + (update ? " from " + info.updateFrom : "");
        final Set<String> done = finished(root, run);
        deleteParts(files);
        final Originals originals = Originals.open(context, update ? files : null);
        final List<Item> items;
        try {
            // Everything is checked before the installed patch stops being whole.
            items = plan(info, originals, files, done);
            for (Map.Entry<String, Long> need : info.src.entrySet()) {
                if (!done.contains(need.getKey()) && originals.size(need.getKey()) != need.getValue()) {
                    throw new IOException(wrongBase);
                }
            }
            checkSpace(files, items);
            if (update) AppFiles.writeText(new File(root, UPDATING), info.updateFrom);
            // Not whole until the marker is back: the runtime must not be given a half-written patch.
            //noinspection ResultOfMethodCallIgnored
            new File(root, MARKER).delete();
            apply(info, items, originals, files, root, run, done, progress, cancel);
        } finally {
            originals.close();
        }
        if (cancel.get()) return;
        if (!update) {
            // Files an older version of this patch wrote and this one doesn't (or leaves to the disc).
            final Set<String> keep = new HashSet<>();
            for (Item item : items) if (item.write || item.finished) keep.add(item.name);
            final File[] all = files.listFiles();
            if (all != null) for (File file : all) if (!keep.contains(file.getName())) AppFiles.deleteRecursively(file);
        }
        final String[] names = files.list();
        try {
            final JSONObject marker = new JSONObject()
                    .put("id", info.id).put("name", info.name).put("version", info.version)
                    .put("description", info.description)
                    .put("files", names != null ? names.length : 0)
                    .put("bytes", AppFiles.folderSize(files));
            AppFiles.writeText(new File(root, MARKER), marker.toString(1));
        } catch (JSONException e) {
            throw new IOException(e.toString());
        }
        //noinspection ResultOfMethodCallIgnored
        new File(root, INSTALLING).delete();
        //noinspection ResultOfMethodCallIgnored
        new File(root, UPDATING).delete();
    }

    /** The stream's payloads in order, each with the file it makes and whether it still has to be written. */
    private static List<Item> plan(Info info, Originals originals, File files, Set<String> done) throws IOException {
        final List<Item> items = new ArrayList<>();
        try {
            final JSONObject man = info.manifest;
            final JSONArray stream = man.getJSONArray("stream");
            final JSONArray dol = man.optJSONArray("dol");
            for (int i = 0; i < stream.length(); ++i) {
                final Item item = new Item();
                item.kind = stream.getJSONArray(i).getString(0);
                item.name = stream.getJSONArray(i).getString(1);
                switch (item.kind) {
                    case "dol":
                        for (int r = 0; dol != null && r < dol.length(); ++r) item.payload += dol.getJSONArray(r).getLong(1);
                        break;
                    case "afs":
                        checkName(item.name);
                        item.afs = planAfs(item.name, originals, man.getJSONObject("afs").getJSONArray(item.name));
                        item.payload = item.afs.payload;
                        item.size = item.afs.total();
                        item.write = item.afs.changed();
                        break;
                    case "whole":
                        checkName(item.name);
                        item.size = item.payload = man.getJSONObject("whole").getLong(item.name);
                        item.write = true;
                        break;
                    default:
                        throw new IOException(Tr.t("This patch needs a newer version of the app."));
                }
                if (item.write && done.contains(item.name) && new File(files, item.name).length() == item.size) {
                    item.write = false;
                    item.finished = true;
                }
                items.add(item);
            }
        } catch (JSONException e) {
            throw new IOException(Tr.t("The patch is damaged."));
        }
        return items;
    }

    /** The game's files sit in files/ itself (linkData.afs, opening.bnr): a name is never a path. */
    private static void checkName(String name) throws IOException {
        if (!name.matches("[A-Za-z0-9_.-]{1,64}") || name.startsWith(".")) throw new IOException(Tr.t("The patch is damaged."));
    }

    /** Archive `name`'s old table (from the disc, or the installed patch for an update) and its new layout. */
    private static Afs planAfs(String name, Originals originals, JSONArray entries) throws IOException, JSONException {
        final String broken = String.format(Tr.t("Your game's %s is damaged, so the patch can't be put on it. "
                + "Choose your ISO or RVZ again."), name);
        final long length = originals.size(name);
        if (length < 16) throw new IOException(broken);
        final Afs a = new Afs();
        a.head = new byte[8];
        originals.read(name, 0, a.head, a.head.length);
        final int count = (int) le32(a.head, 4);
        if (a.head[0] != 'A' || a.head[1] != 'F' || a.head[2] != 'S' || count <= 0 || count > (1 << 20)) {
            throw new IOException(broken);
        }
        final byte[] table = new byte[8 * count + 8];
        originals.read(name, 8, table, table.length);
        a.offsets = new long[count];
        a.sizes = new long[count];
        for (int i = 0; i < count; ++i) {
            a.offsets[i] = le32(table, 8 * i);
            a.sizes[i] = le32(table, 8 * i + 4);
            if (a.offsets[i] + a.sizes[i] > length) throw new IOException(broken);
        }
        a.nameTableOffset = le32(table, 8 * count);
        a.nameTableSize = le32(table, 8 * count + 4);
        if (a.nameTableOffset + a.nameTableSize > length || 8 + table.length > a.offsets[0]) throw new IOException(broken);
        int last = -1;
        for (int i = 0; i < entries.length(); ++i) {
            final int index = entries.getJSONArray(i).getInt(0);
            final long size = entries.getJSONArray(i).getLong(1);
            // The payloads come in entry order, as the archive is written.
            if (index <= last || index >= count || size < 0) throw new IOException(Tr.t("The patch is damaged."));
            last = index;
            a.replaced.put(index, size);
            a.payload += size;
        }
        a.newOffsets = new long[count];
        a.newSizes = new long[count];
        long pos = a.offsets[0];
        for (int i = 0; i < count; ++i) {
            final Long size = a.replaced.get(i);
            a.newOffsets[i] = pos;
            a.newSizes[i] = size != null ? size : a.sizes[i];
            pos += a.newSizes[i] + (AFS_ALIGN - a.newSizes[i] % AFS_ALIGN) % AFS_ALIGN;
        }
        a.end = pos;
        if (a.total() > 0xFFFFFFFFL) throw new IOException(Tr.t("The patch is damaged."));
        return a;
    }

    /**
     * Room for the files still to write, one at a time: each is written beside the one it replaces, which goes
     * only once it is whole.
     */
    private static void checkSpace(File files, List<Item> items) throws IOException {
        long grown = 0, peak = 0;
        for (Item item : items) {
            if (!item.write) continue;
            peak = Math.max(peak, grown + item.size);
            grown += item.size - new File(files, item.name).length();
        }
        final long need = peak + (64L << 20);
        final long free = files.getUsableSpace();
        if (free < need) {
            throw new IOException(String.format(Locale.ROOT,
                    Tr.t("Not enough space: the patch needs %.1f GB on the phone's storage, %.1f GB is free."),
                    need / 1e9, free / 1e9));
        }
    }

    /** Thrown by Counter when the player stopped the install. */
    private static final class Stopped extends RuntimeException {}

    /** Bytes written (and kept from an earlier try) against all of them, told every 8 MiB and per file. */
    private static final class Counter {
        private final Progress progress;
        private final AtomicBoolean cancel;
        private final long total;
        private final int totalFiles;
        private long done, told;
        private int files;

        Counter(Progress progress, AtomicBoolean cancel, long done, long total, int files, int totalFiles) {
            this.progress = progress;
            this.cancel = cancel;
            this.done = done;
            this.total = total;
            this.files = files;
            this.totalFiles = totalFiles;
        }

        void add(long bytes) {
            done += bytes;
            if (cancel.get()) throw new Stopped();
            if (done - told < (8 << 20)) return;
            told = done;
            progress.update(done, total, files, totalFiles);
        }

        void fileDone() {
            ++files;
            told = done;
            progress.update(done, total, files, totalFiles);
        }
    }

    private static void apply(Info info, List<Item> items, Originals originals, File files, File root, String run,
                              Set<String> done, Progress progress, AtomicBoolean cancel) throws IOException {
        long total = 0, kept = 0;
        int totalFiles = 0, keptFiles = 0;
        for (Item item : items) {
            if (!item.write && !item.finished) continue;
            total += item.size;
            ++totalFiles;
            if (item.finished) {
                kept += item.size;
                ++keptFiles;
            }
        }
        final Counter counter = new Counter(progress, cancel, kept, total, keptFiles, totalFiles);
        progress.update(kept, total, keptFiles, totalFiles);
        final byte[] buffer = new byte[CHUNK];
        try (Payload payload = new Payload(info.file, info.payloadStart)) {
            for (Item item : items) {
                if (cancel.get()) return;
                if (!item.write) {
                    payload.skip(item.payload);
                    continue;
                }
                final File out = new File(files, item.name);
                final File part = new File(files, item.name + ".part");
                try (FileOutputStream file = new FileOutputStream(part)) {
                    final OutputStream stream = new BufferedOutputStream(file, 1 << 20);
                    if (item.afs != null) writeAfs(item, originals, payload, stream, buffer, counter);
                    else payload.copy(stream, item.size, counter);
                    stream.flush();
                    file.getFD().sync();
                } catch (Stopped e) {
                    //noinspection ResultOfMethodCallIgnored
                    part.delete();
                    return;
                } catch (IOException | RuntimeException e) {
                    //noinspection ResultOfMethodCallIgnored
                    part.delete();
                    throw e;
                }
                if (part.length() != item.size) {
                    //noinspection ResultOfMethodCallIgnored
                    part.delete();
                    throw new IOException(item.name + ": " + Tr.t("The patch is damaged."));
                }
                originals.release(item.name);  // an update read it from the file it now replaces
                //noinspection ResultOfMethodCallIgnored
                out.delete();
                if (!part.renameTo(out)) throw new IOException(Tr.t("Couldn't write ") + out);
                done.add(item.name);
                writeFinished(root, run, done);
                counter.fileDone();
            }
        }
    }

    /** The archive as patch_wii.py lays it out: header and new table, the entries, the name table. */
    private static void writeAfs(Item item, Originals originals, Payload payload, OutputStream out, byte[] buffer,
                                 Counter counter) throws IOException {
        final Afs a = item.afs;
        final int count = a.offsets.length;
        final byte[] header = new byte[(int) a.offsets[0]];  // zero past the table, up to the first entry
        final ByteBuffer table = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
        table.put(a.head);
        for (int i = 0; i < count; ++i) table.putInt((int) a.newOffsets[i]).putInt((int) a.newSizes[i]);
        table.putInt((int) a.end).putInt((int) a.nameTableSize);
        out.write(header);
        counter.add(header.length);
        long pos = header.length;
        for (int i = 0; i < count; ++i) {
            pos = zeros(out, pos, a.newOffsets[i], counter);
            if (a.replaced.containsKey(i)) payload.copy(out, a.newSizes[i], counter);
            else copy(originals, item.name, a.offsets[i], a.newSizes[i], out, buffer, counter);
            pos += a.newSizes[i];
        }
        zeros(out, pos, a.end, counter);
        copy(originals, item.name, a.nameTableOffset, a.nameTableSize, out, buffer, counter);
    }

    private static final byte[] ZEROS = new byte[AFS_ALIGN];

    /** Zero bytes from `pos` up to `to`; returns `to`. */
    private static long zeros(OutputStream out, long pos, long to, Counter counter) throws IOException {
        while (pos < to) {
            final int n = (int) Math.min(ZEROS.length, to - pos);
            out.write(ZEROS, 0, n);
            counter.add(n);
            pos += n;
        }
        return pos;
    }

    private static void copy(Originals originals, String name, long offset, long size, OutputStream out, byte[] buffer,
                             Counter counter) throws IOException {
        while (size > 0) {
            final int n = (int) Math.min(size, buffer.length);
            originals.read(name, offset, buffer, n);
            out.write(buffer, 0, n);
            counter.add(n);
            offset += n;
            size -= n;
        }
    }

    /** The files an install of `run` (a version, and for an update the one it goes over) finished before it stopped. */
    private static Set<String> finished(File root, String run) {
        final Set<String> done = new HashSet<>();
        try {
            final JSONObject o = new JSONObject(AppFiles.readText(new File(root, INSTALLING)));
            final JSONArray names = o.optJSONArray("done");
            if (run.equals(o.optString("run")) && names != null) {
                for (int i = 0; i < names.length(); ++i) done.add(names.getString(i));
            }
        } catch (JSONException e) {
            // none, or another version's
        }
        return done;
    }

    private static void writeFinished(File root, String run, Set<String> done) throws IOException {
        try {
            AppFiles.writeText(new File(root, INSTALLING), new JSONObject().put("run", run)
                    .put("done", new JSONArray(done)).toString());
        } catch (JSONException e) {
            throw new IOException(e.toString());
        }
    }

    /** What a stopped install was writing when it stopped: started again from the start. */
    private static void deleteParts(File files) {
        final File[] parts = files.listFiles((dir, name) -> name.endsWith(".part"));
        if (parts != null) for (File part : parts) AppFiles.deleteRecursively(part);
    }

    // --- the patch's payloads ----------------------------------------------------------------------

    /** The patch's one zlib stream, inflated as it is used. */
    private static final class Payload implements AutoCloseable {
        private final InputStream in;
        private final Inflater inflater = new Inflater();
        private final byte[] input = new byte[1 << 16];
        private final byte[] buffer = new byte[1 << 20];

        Payload(File file, long start) throws IOException {
            final FileInputStream stream = new FileInputStream(file);
            try {
                stream.getChannel().position(start);
            } catch (IOException e) {
                stream.close();
                throw e;
            }
            in = stream;
        }

        /** Up to `length` (at least 1) inflated bytes into `out`; at least one. */
        private int inflate(byte[] out, int offset, int length) throws IOException {
            try {
                while (true) {
                    final int got = inflater.inflate(out, offset, length);
                    if (got > 0) return got;
                    if (inflater.finished() || inflater.needsDictionary()) break;
                    if (inflater.needsInput()) {
                        final int read = in.read(input);
                        if (read < 0) break;
                        inflater.setInput(input, 0, read);
                    }
                }
            } catch (DataFormatException e) {
                throw new IOException(Tr.t("The patch is damaged."));
            }
            throw new IOException(Tr.t("The patch is incomplete. Download it again."));
        }

        void copy(OutputStream out, long size, Counter counter) throws IOException {
            while (size > 0) {
                final int got = inflate(buffer, 0, (int) Math.min(size, buffer.length));
                out.write(buffer, 0, got);
                counter.add(got);
                size -= got;
            }
        }

        void skip(long size) throws IOException {
            while (size > 0) size -= inflate(buffer, 0, (int) Math.min(size, buffer.length));
        }

        @Override
        public void close() throws IOException {
            inflater.end();
            in.close();
        }
    }

    // --- the original files ------------------------------------------------------------------------

    /**
     * The game's files the patch is made from: the ISO/RVZ in Read mode (DiscImport), else the unpacked folder;
     * for an update, the installed patch's own files first. The mods (ModLayer) read the original disc through it
     * (installed null), and the archives their members go over (installed: the patch in use's files).
     */
    static final class Originals implements AutoCloseable {
        private final File unpacked;
        private final File installed;
        private final ParcelFileDescriptor file;
        private final long disc;
        private final Map<String, RandomAccessFile> open = new HashMap<>();

        private Originals(File unpacked, File installed, ParcelFileDescriptor file, long disc) {
            this.unpacked = unpacked;
            this.installed = installed;
            this.file = file;
            this.disc = disc;
        }

        static Originals open(Context context, File installed) throws IOException {
            final Uri source = AppFiles.gameSource(context);
            if (source == null) return new Originals(new File(AppFiles.gameDir(context), "files"), installed, null, 0);
            final ParcelFileDescriptor file = context.getContentResolver().openFileDescriptor(source, "r");
            if (file == null) throw new IOException(Tr.t("Couldn't open that file."));
            try {
                return new Originals(null, installed, file, DiscImport.openGame(file.getFd()));
            } catch (IOException | RuntimeException e) {
                file.close();
                throw e;
            }
        }

        /** The file `name` is read from on the phone's storage, or null when it comes from the disc image. */
        private File local(String name) {
            if (installed != null) {
                final File own = new File(installed, name);
                if (own.isFile()) return own;
            }
            return unpacked != null ? new File(unpacked, name) : null;
        }

        /** The size of the game's file `name` (in files/), or -1 when there is none. */
        long size(String name) {
            final File local = local(name);
            if (local != null) return local.isFile() ? local.length() : -1;
            return DiscImport.gameFileSize(disc, "files/" + name);
        }

        void read(String name, long offset, byte[] buffer, int length) throws IOException {
            final File local = local(name);
            if (local == null) {
                DiscImport.readGameFile(disc, "files/" + name, offset, buffer, length);
                return;
            }
            RandomAccessFile f = open.get(name);
            if (f == null) {
                f = new RandomAccessFile(local, "r");
                open.put(name, f);
            }
            f.seek(offset);
            try {
                f.readFully(buffer, 0, length);
            } catch (EOFException e) {
                throw new IOException(String.format(Tr.t("Your game's %s is damaged, so the patch can't be put on it. "
                        + "Choose your ISO or RVZ again."), name));
            }
        }

        /** Done with `name`: its file can be replaced. */
        void release(String name) {
            final RandomAccessFile f = open.remove(name);
            if (f == null) return;
            try {
                f.close();
            } catch (IOException ignored) {
            }
        }

        @Override
        public void close() {
            for (RandomAccessFile f : open.values()) {
                try {
                    f.close();
                } catch (IOException ignored) {
                }
            }
            open.clear();
            if (file == null) return;
            DiscImport.closeGame(disc);
            try {
                file.close();
            } catch (IOException ignored) {
            }
        }
    }

    // --- bytes ---------------------------------------------------------------------------------------

    private static int le32(DataInputStream in) throws IOException {
        final byte[] b = new byte[4];
        in.readFully(b);
        return (int) le32(b, 0);
    }

    private static long le32(byte[] b, int at) {
        return (b[at] & 0xFFL) | (b[at + 1] & 0xFFL) << 8 | (b[at + 2] & 0xFFL) << 16 | (b[at + 3] & 0xFFL) << 24;
    }
}
