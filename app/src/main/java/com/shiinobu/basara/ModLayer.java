package com.shiinobu.basara;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * The mods' layer (tools/b-mod.md, "Applying"): what the active mods make, over the active patch's files (or the
 * original disc's), lowest priority first, every member and file checked against the original disc by SHA-1. Written
 * to <layers>/<key>: layer.json, and files/, a disc-shaped overlay root the runtime lays over the patch (Config.toml
 * overlay_roots = [layer files, patch]: the first root wins), holding
 * - the whole files the mods change or add (opening.bnr, ...);
 * - .afs/: per archive the members the mods make, its new table and a piece map (AfsArchive.writeMap), which the
 *   runtime's dvd.cpp serves as the archive: the 944 MB and 1.4 GB archives are never copied. The map goes over the
 *   archive the patch in use has (or the disc's), so the patch's members stay where no mod changes them; the
 *   archive's .alg goes with the map.
 * A mod whose check fails is refused whole: the layer is built again without it, and layer.json says why. The order,
 * Utage's: the mods win over the translation patch, which wins over the disc; of two mods, the higher in the list wins
 * the member (or the whole file). Plain Java: a PC test harness can run it.
 */
final class ModLayer {
    static final String MARKER = "layer.json";
    /** The layer's disc-shaped overlay root, and the piece maps' folder in it (dvd.cpp ScanOverlayRoot). */
    static final String ROOT = "files", PIECES = ".afs";
    private static final String MERGE = "b2hmod-merge-1";
    /** A whole file a mod changes is held in memory (opening.bnr is 0.5 MB): larger ones are refused. */
    private static final long WHOLE_FILE_MAX = 64L << 20;
    private static final long MEMBER_MAX = 256L << 20;

    private ModLayer() {}

    private static String t(String english) { return ModPackage.t(english); }

    /** A source of game files by name (below files/): the original disc, or the files the mods go over. */
    interface Files {
        /** Its size, or -1 when there is no such file. */
        long size(String name) throws IOException;

        void read(String name, long offset, byte[] buffer, int length) throws IOException;
    }

    interface Progress {
        void update(int done, int total, String path);
    }

    /** An installed mod as the layer takes it: its package and what identifies this copy of it. */
    static final class Mod {
        final String id, version, sha256;
        final File packageFile;
        final ModPackage.Manifest manifest;

        Mod(String id, String version, String sha256, File packageFile, ModPackage.Manifest manifest) {
            this.id = id;
            this.version = version;
            this.sha256 = sha256;
            this.packageFile = packageFile;
            this.manifest = manifest;
        }

        String name() { return manifest != null ? manifest.name : id; }
    }

    /** What a build made (also read back from layer.json). */
    static final class Result {
        String key = "", base = "";
        final List<String> kept = new ArrayList<>();                     // apply order
        final Map<String, String> refused = new LinkedHashMap<>();        // id -> why
        final Map<String, Set<String>> overriddenBy = new LinkedHashMap<>();  // id -> mods that win some of its parts
        final Map<String, Integer> sharedWithPatch = new LinkedHashMap<>();   // id -> members/files the patch changed too
        final List<String> files = new ArrayList<>();                    // disc files the layer changes
        final Map<String, String> extra = new LinkedHashMap<>();         // the caller's own notes (game file...)
    }

    /** A mod refused while merging: the build starts again without it. */
    private static final class Refusal extends Exception {
        final String id;

        Refusal(String id, String reason) {
            super(reason);
            this.id = id;
        }
    }

    /** "jp" for the original game, else "<patch id>@<version>". */
    static String baseTag(String patchId, String patchVersion) {
        return patchId == null || patchId.isEmpty() ? "jp" : patchId + "@" + (patchVersion == null ? "" : patchVersion);
    }

    /** The layer key: sha1(MERGE + base + per mod in apply order id@version:sha256), hex. */
    static String key(String baseTag, List<Mod> applyOrder) {
        final StringBuilder s = new StringBuilder(MERGE).append(baseTag);
        for (Mod m : applyOrder) s.append(m.id).append('@').append(m.version).append(':').append(m.sha256);
        return hex(sha1(s.toString().getBytes(StandardCharsets.UTF_8)));
    }

    /**
     * The rules checked before merging (app version, base, conflicts, requires): id -> why, for the mods that stay
     * off. `applyOrder` lowest priority first; a conflict keeps the higher one.
     */
    static Map<String, String> precheck(List<Mod> applyOrder, String appVersion, String baseTag) {
        return precheck(applyOrder, appVersion, baseTag, Collections.emptyMap());
    }

    /** precheck, with `already` refused (while merging) before the conflicts and requires are weighed. */
    private static Map<String, String> precheck(List<Mod> applyOrder, String appVersion, String baseTag,
                                                Map<String, String> already) {
        final Map<String, String> refused = new LinkedHashMap<>(already);
        final String baseId = baseTag.contains("@") ? baseTag.substring(0, baseTag.indexOf('@')) : baseTag;
        for (Mod m : applyOrder) {
            final ModPackage.Manifest mf = m.manifest;
            if (refused.containsKey(m.id)) continue;
            if (mf == null) {
                refused.put(m.id, t("The mod package is damaged."));
            } else if (!mf.appMin.isEmpty() && appVersion != null && ModPackage.compareVersions(appVersion, mf.appMin) < 0) {
                refused.put(m.id, String.format(t("Needs app version %s or newer."), mf.appMin));
            } else if (!mf.basesAny && !mf.tested.contains(baseTag) && !mf.tested.contains(baseId)) {
                refused.put(m.id, String.format(t("Made only for: %s."), String.join(", ", mf.tested)));
            }
        }
        // Conflicts: from the top of the list down, a mod is kept unless it clashes with one kept already.
        final List<Mod> kept = new ArrayList<>();
        for (int i = applyOrder.size() - 1; i >= 0; --i) {
            final Mod m = applyOrder.get(i);
            if (refused.containsKey(m.id)) continue;
            Mod clash = null;
            for (Mod k : kept) {
                if (m.manifest.conflicts.contains(k.id) || k.manifest.conflicts.contains(m.id)) clash = k;
            }
            if (clash != null) refused.put(m.id, String.format(t("Can't be on together with %s."), clash.name()));
            else kept.add(0, m);
        }
        // Requires: each one on and lower in priority; refusing one may break another, so until nothing changes.
        for (boolean again = true; again; ) {
            again = false;
            for (int i = 0; i < kept.size(); ++i) {
                final Mod m = kept.get(i);
                for (String need : m.manifest.requires) {
                    int at = -1;
                    for (int j = 0; j < kept.size(); ++j) if (kept.get(j).id.equals(need)) at = j;
                    if (at >= 0 && at < i) continue;
                    String needName = need;
                    for (Mod a : applyOrder) if (a.id.equals(need)) needName = a.name();
                    refused.put(m.id, at < 0 ? String.format(t("Needs the mod %s, turned on."), needName)
                            : String.format(t("Needs %s below it in the list."), needName));
                    kept.remove(i);
                    again = true;
                    break;
                }
                if (again) break;
            }
        }
        return refused;
    }

    /**
     * Which mods win parts of each mod (the same member as the manifests name it, or the whole file), from the
     * manifests alone: id -> the ids above it that override some of it. `applyOrder` lowest priority first.
     */
    static Map<String, Set<String>> overrides(List<Mod> applyOrder) {
        final Map<String, Set<String>> out = new LinkedHashMap<>();
        final Map<String, String> owner = new HashMap<>();  // "path|member key" or "path|*" -> id
        for (Mod m : applyOrder) {
            if (m.manifest == null) continue;
            for (ModPackage.Target target : m.manifest.files) {
                final String path = target.path.toLowerCase(Locale.ROOT);
                if (!target.afs) {
                    final String prev = owner.put(path + "|*", m.id);
                    if (prev != null && !prev.equals(m.id)) out.computeIfAbsent(prev, k -> new LinkedHashSet<>()).add(m.id);
                    continue;
                }
                for (ModPackage.Op op : target.ops) {
                    final String prev = owner.put(path + "|" + op.key(), m.id);
                    if (prev != null && !prev.equals(m.id)) out.computeIfAbsent(prev, k -> new LinkedHashSet<>()).add(m.id);
                }
            }
        }
        return out;
    }

    /** The finished layer for `key` under `layers` (its marker written last), or null. */
    static File ready(File layers, String key) {
        if (layers == null || key == null) return null;
        final File dir = new File(layers, key);
        return new File(dir, MARKER).isFile() ? dir : null;
    }

    /**
     * Builds the layer for `applyOrder` (lowest priority first) into `layers`/<key>: `disc` the original game's
     * files, `base` the files the mods go over (the patch in use's first, then the disc's). Written to a temporary
     * folder first and renamed when whole; the other layers there are deleted. Thrown when it can't be made at all
     * (the game file can't be read, no space); a mod that fails its checks is only left out (Result.refused).
     * Returns null when `cancel` was set.
     */
    static Result build(File layers, Files disc, Files base, boolean patched, List<Mod> applyOrder, String baseTag,
                        String appVersion, Map<String, String> extra, Progress progress, AtomicBoolean cancel)
            throws IOException {
        final String key = key(baseTag, applyOrder);
        if (!layers.isDirectory() && !layers.mkdirs()) throw new IOException(t("Couldn't write ") + layers);
        final File temp = new File(layers, key + ".tmp-" + Long.toHexString(System.nanoTime()));
        final Map<String, String> failedMerge = new LinkedHashMap<>();
        Result result;
        try {
            while (true) {
                deleteRecursively(temp);
                // A mod refused while merging may break another's "requires": the rules are weighed again.
                final Map<String, String> refused = precheck(applyOrder, appVersion, baseTag, failedMerge);
                final List<Mod> active = new ArrayList<>();
                for (Mod m : applyOrder) if (!refused.containsKey(m.id)) active.add(m);
                result = new Result();
                result.refused.putAll(refused);
                try {
                    if (!merge(new File(temp, ROOT), disc, base, patched, active, result, progress, cancel)) {
                        deleteRecursively(temp);
                        return null;
                    }
                    break;
                } catch (Refusal r) {
                    failedMerge.put(r.id, r.getMessage());
                }
            }
            result.key = key;
            result.base = baseTag;
            if (extra != null) result.extra.putAll(extra);
            writeText(new File(temp, MARKER), toJson(result));
            final File done = new File(layers, key);
            deleteRecursively(done);
            if (!temp.renameTo(done)) throw new IOException(t("Couldn't write ") + done);
        } catch (IOException | RuntimeException | Error e) {
            deleteRecursively(temp);
            throw e;
        }
        // Layers of other mod lists or patches: made again when they come back (they hold only what the mods made).
        final File[] others = layers.listFiles();
        if (others != null) {
            for (File other : others) {
                if (other.getName().equals(key)) continue;
                // Another process's build in progress (the game's own, as a fallback) is left alone for a while.
                if (other.getName().contains(".tmp-") && System.currentTimeMillis() - other.lastModified() < 10 * 60_000L) continue;
                deleteRecursively(other);
            }
        }
        return result;
    }

    /** The members a merge made for one archive: index -> the mod that won it and its size. */
    private static final class Made {
        final String owner;
        final long size;

        Made(String owner, long size) {
            this.owner = owner;
            this.size = size;
        }
    }

    /** The merge into `root` (the layer's overlay root); false when cancelled. */
    private static boolean merge(File root, Files disc, Files base, boolean patched, List<Mod> active, Result result,
                                 Progress progress, AtomicBoolean cancel) throws IOException, Refusal {
        final TreeSet<String> paths = new TreeSet<>();
        for (Mod m : active) for (ModPackage.Target target : m.manifest.files) paths.add(target.path);
        final Map<String, ModPackage> packages = new HashMap<>();
        final Map<String, Set<String>> overriddenBy = new LinkedHashMap<>();
        final Map<String, Integer> shared = new LinkedHashMap<>();
        try {
            for (Mod m : active) {
                try {
                    packages.put(m.id, ModPackage.open(m.packageFile));
                } catch (IOException e) {
                    throw new Refusal(m.id, e.getMessage());
                }
            }
            int done = 0;
            for (String path : paths) {
                if (cancel != null && cancel.get()) return false;
                if (progress != null) progress.update(done, paths.size(), path);
                final long originalSize = disc.size(path);
                boolean afs = false;
                for (Mod m : active) for (ModPackage.Target t : m.manifest.files) if (t.path.equals(path) && t.afs) afs = true;
                if (afs) mergeArchive(root, disc, base, patched, path, originalSize, active, packages, overriddenBy, shared);
                else mergeFile(root, disc, base, patched, path, originalSize, active, packages, overriddenBy, shared);
                result.files.add(path);
                ++done;
            }
            if (progress != null) progress.update(done, paths.size(), "");
        } finally {
            for (ModPackage p : packages.values()) p.close();
        }
        for (Mod m : active) result.kept.add(m.id);
        result.overriddenBy.putAll(overriddenBy);
        result.sharedWithPatch.putAll(shared);
        return true;
    }

    /** A whole file (kind "file"): each mod's result in turn, the highest one's written. */
    private static void mergeFile(File root, Files disc, Files base, boolean patched, String path, long originalSize,
                                  List<Mod> active, Map<String, ModPackage> packages,
                                  Map<String, Set<String>> overriddenBy, Map<String, Integer> shared)
            throws IOException, Refusal {
        byte[] original = null;
        byte[] made = null;
        String owner = null;
        for (Mod m : active) {
            ModPackage.Target target = null;
            for (ModPackage.Target t : m.manifest.files) if (t.path.equals(path)) target = t;
            if (target == null) continue;
            if (target.afs) throw new Refusal(m.id, String.format(t("Another mod changes %s member by member."), path));
            final ModPackage.Op op = target.ops.get(0);
            byte[] source = null;
            if (!op.op.equals("add")) {
                if (originalSize != target.origSize || originalSize > WHOLE_FILE_MAX) throw new Refusal(m.id, notOriginal(path));
                if (original == null) original = readAll(disc, path, originalSize);
                if (original.length != op.srcSize || !hex(sha1(original)).equals(op.srcSha1)) {
                    throw new Refusal(m.id, notOriginal(path));
                }
                source = original;
            }
            final byte[] result = result(m, packages.get(m.id), op, source, path);
            if (owner != null && !owner.equals(m.id)) addTo(overriddenBy, owner, m.id);
            owner = m.id;
            made = result;
        }
        if (made == null) return;
        // The patch changed it too: the mod's whole file is used.
        if (patched && originalSize >= 0 && originalSize <= WHOLE_FILE_MAX) {
            final long baseSize = base.size(path);
            if (baseSize != originalSize || (baseSize >= 0 && !Arrays.equals(readAll(base, path, baseSize),
                    original != null ? original : readAll(disc, path, originalSize)))) {
                shared.merge(owner, 1, Integer::sum);
            }
        }
        writeFile(new File(root, path), made);
    }

    /**
     * An archive (kind "afs"): each mod's members in turn, checked against the original disc's archive, the highest
     * mod's member kept; then the piece map over the archive the mods go over (AfsArchive.writeMap).
     */
    private static void mergeArchive(File root, Files disc, Files base, boolean patched, String path, long originalSize,
                                     List<Mod> active, Map<String, ModPackage> packages,
                                     Map<String, Set<String>> overriddenBy, Map<String, Integer> shared)
            throws IOException, Refusal {
        final File pieces = new File(root, PIECES);
        final File members = new File(pieces, path);
        AfsArchive original = null;
        final TreeMap<Integer, Made> made = new TreeMap<>();
        for (Mod m : active) {
            ModPackage.Target target = null;
            for (ModPackage.Target t : m.manifest.files) if (t.path.equals(path)) target = t;
            if (target == null) continue;
            if (!target.afs) throw new Refusal(m.id, String.format(t("Another mod changes %s member by member."), path));
            if (originalSize < 0 || originalSize != target.origSize) throw new Refusal(m.id, notOriginal(path));
            if (original == null) {
                try {
                    original = AfsArchive.read(reader(disc, path), path);
                } catch (IOException e) {
                    throw new Refusal(m.id, notOriginal(path));
                }
            }
            final Map<Integer, String> mine = new HashMap<>();
            for (ModPackage.Op op : target.ops) {
                final int index = resolve(original, op, m, path);
                if (mine.put(index, op.label()) != null) {
                    throw new Refusal(m.id, t("The mod package is damaged.") + " (" + path + ": " + op.label() + " twice)");
                }
                final long srcSize = original.sizes[index];
                if (srcSize != op.srcSize || srcSize > MEMBER_MAX) throw new Refusal(m.id, notOriginal(path));
                byte[] source = null;
                if (op.op.equals("patch")) {
                    source = new byte[(int) srcSize];
                    disc.read(path, original.offsets[index], source, source.length);
                    if (!hex(sha1(source)).equals(op.srcSha1)) throw new Refusal(m.id, notOriginal(path));
                } else if (!sha1Of(disc, path, original.offsets[index], srcSize).equals(op.srcSha1)) {
                    throw new Refusal(m.id, notOriginal(path));
                }
                final byte[] bytes = result(m, packages.get(m.id), op, source, path);
                final Made prev = made.put(index, new Made(m.id, bytes.length));
                if (prev != null && !prev.owner.equals(m.id)) addTo(overriddenBy, prev.owner, m.id);
                writeFile(new File(members, index + ".bin"), bytes);
            }
        }
        if (original == null || made.isEmpty()) return;
        // The archive the members go over: the patch's when it has one (its other members stay), else the disc's.
        final AfsArchive over;
        try {
            over = patched ? AfsArchive.read(reader(base, path), path) : original;
        } catch (IOException e) {
            throw new IOException(String.format(t("The patch's %s is damaged. Install the patch again."), path));
        }
        if (over.count != original.count) {
            throw new IOException(String.format(t("The patch's %s doesn't fit the disc's. Install the patch again."), path));
        }
        final Map<Integer, String> files = new TreeMap<>();
        final Map<Integer, Long> sizes = new TreeMap<>();
        final Map<String, Integer> sharedHere = new HashMap<>();
        for (Map.Entry<Integer, Made> e : made.entrySet()) {
            final int i = e.getKey();
            files.put(i, path + "/" + i + ".bin");
            sizes.put(i, e.getValue().size);
            if (patched && changedByPatch(disc, base, path, original, over, i)) sharedHere.merge(e.getValue().owner, 1, Integer::sum);
        }
        for (Map.Entry<String, Integer> e : sharedHere.entrySet()) shared.merge(e.getKey(), e.getValue(), Integer::sum);
        // The archive's .alg names where its member data ends: it goes with the map (dvd.cpp registers it only while
        // the map is used).
        final Map<String, String> also = new LinkedHashMap<>();
        final String algName = path.replaceAll("(?i)\\.afs$", "") + ".alg";
        final long algSize = algName.equals(path) ? -1 : base.size(algName);
        final AfsArchive.Layout layout = over.layout(sizes);
        if (algSize > 0 && algSize < 4096) {
            final byte[] alg = AfsArchive.alg(readAll(base, algName, algSize), layout.end);
            if (alg != null) {
                writeFile(new File(members, algName), alg);
                also.put(algName, path + "/" + algName);
            }
        }
        over.writeMap(pieces, path, path, files, sizes, also);
    }

    /** The member `op` names in the original archive; refused when it has none, or names several. */
    private static int resolve(AfsArchive original, ModPackage.Op op, Mod m, String path) throws Refusal {
        if (op.index >= 0) {
            if (op.index >= original.count || (op.member != null && !original.name(op.index).equalsIgnoreCase(op.member))) {
                throw new Refusal(m.id, String.format(t("Your game's %s has no %s: the mod is for another version of the "
                        + "game."), path, op.label()));
            }
            return op.index;
        }
        final int index = original.indexOf(op.member);
        if (index == -1) {
            throw new Refusal(m.id, String.format(t("Your game's %s has no %s: the mod is for another version of the "
                    + "game."), path, op.label()));
        }
        if (index < 0) {
            throw new Refusal(m.id, String.format(t("%s holds several %s: the mod must name it by its index."), path,
                    op.label()));
        }
        return index;
    }

    /** Whether the patch's member `i` differs from the original's (sizes, then the bytes of one up to 16 MB). */
    private static boolean changedByPatch(Files disc, Files base, String path, AfsArchive original, AfsArchive over, int i)
            throws IOException {
        if (over.sizes[i] != original.sizes[i]) return true;
        if (original.sizes[i] > (16L << 20)) return false;
        return !sha1Of(disc, path, original.offsets[i], original.sizes[i])
                .equals(sha1Of(base, path, over.offsets[i], over.sizes[i]));
    }

    /** The checked result of a patch, replace or add op. */
    private static byte[] result(Mod m, ModPackage pkg, ModPackage.Op op, byte[] source, String path) throws Refusal {
        final byte[] made;
        try {
            final byte[] payload = pkg.payload(op.payload, MEMBER_MAX);
            made = op.op.equals("patch") ? Vcdiff.decode(source, payload, (int) op.dstSize) : payload;
        } catch (IOException | RuntimeException e) {
            throw new Refusal(m.id, t("The mod package is damaged.") + " (" + path + ")");
        }
        if (made.length != op.dstSize || !hex(sha1(made)).equals(op.dstSha1)) {
            throw new Refusal(m.id, t("The mod package is damaged.") + " (" + path + ")");
        }
        return made;
    }

    private static void addTo(Map<String, Set<String>> map, String id, String by) {
        map.computeIfAbsent(id, k -> new LinkedHashSet<>()).add(by);
    }

    private static String notOriginal(String path) {
        return String.format(t("Your game's %s isn't the original disc's, so the mod can't be put on it."), path);
    }

    // --- reading the game -----------------------------------------------------------------------------

    private static AfsArchive.Reader reader(Files files, String path) {
        return new AfsArchive.Reader() {
            @Override
            public long size() throws IOException {
                return files.size(path);
            }

            @Override
            public void read(long offset, byte[] buffer, int length) throws IOException {
                files.read(path, offset, buffer, length);
            }
        };
    }

    private static byte[] readAll(Files files, String path, long size) throws IOException {
        if (size < 0 || size > WHOLE_FILE_MAX) throw new IOException(notOriginal(path));
        final byte[] bytes = new byte[(int) size];
        if (size > 0) files.read(path, 0, bytes, bytes.length);
        return bytes;
    }

    /** SHA-1 (hex) of `size` bytes at `offset` of `path`, read 4 MiB at a time. */
    private static String sha1Of(Files files, String path, long offset, long size) throws IOException {
        final MessageDigest digest = sha1();
        final byte[] buffer = new byte[(int) Math.min(size, 4 << 20)];
        while (size > 0) {
            final int n = (int) Math.min(size, buffer.length);
            files.read(path, offset, buffer, n);
            digest.update(buffer, 0, n);
            offset += n;
            size -= n;
        }
        return hex(digest.digest());
    }

    // --- layer.json -----------------------------------------------------------------------------------

    static String toJson(Result r) {
        final StringBuilder s = new StringBuilder("{\n");
        s.append(" \"key\": ").append(q(r.key)).append(",\n");
        s.append(" \"base\": ").append(q(r.base)).append(",\n");
        s.append(" \"kept\": ").append(list(r.kept)).append(",\n");
        s.append(" \"refused\": {");
        boolean first = true;
        for (Map.Entry<String, String> e : r.refused.entrySet()) {
            s.append(first ? "" : ", ").append(q(e.getKey())).append(": ").append(q(e.getValue()));
            first = false;
        }
        s.append("},\n \"overridden_by\": {");
        first = true;
        for (Map.Entry<String, Set<String>> e : r.overriddenBy.entrySet()) {
            s.append(first ? "" : ", ").append(q(e.getKey())).append(": ").append(list(new ArrayList<>(e.getValue())));
            first = false;
        }
        s.append("},\n \"shared_with_patch\": {");
        first = true;
        for (Map.Entry<String, Integer> e : r.sharedWithPatch.entrySet()) {
            s.append(first ? "" : ", ").append(q(e.getKey())).append(": ").append(e.getValue());
            first = false;
        }
        s.append("},\n \"extra\": {");
        first = true;
        for (Map.Entry<String, String> e : r.extra.entrySet()) {
            s.append(first ? "" : ", ").append(q(e.getKey())).append(": ").append(q(e.getValue()));
            first = false;
        }
        s.append("},\n \"files\": ").append(list(r.files)).append("\n}\n");
        return s.toString();
    }

    /** layer.json of the layer at `dir`, or null. */
    static Result readInfo(File dir) {
        if (dir == null) return null;
        final File marker = new File(dir, MARKER);
        if (!marker.isFile() || marker.length() > (1 << 20)) return null;
        try {
            final Object root = new ModPackage.Json(new String(java.nio.file.Files.readAllBytes(marker.toPath()),
                    StandardCharsets.UTF_8)).document();
            if (!(root instanceof Map)) return null;
            final Map<?, ?> o = (Map<?, ?>) root;
            final Result r = new Result();
            r.key = String.valueOf(o.get("key"));
            r.base = String.valueOf(o.get("base"));
            for (Object v : asList(o.get("kept"))) r.kept.add(String.valueOf(v));
            for (Object v : asList(o.get("files"))) r.files.add(String.valueOf(v));
            for (Map.Entry<?, ?> e : asMap(o.get("refused")).entrySet()) r.refused.put(String.valueOf(e.getKey()), String.valueOf(e.getValue()));
            for (Map.Entry<?, ?> e : asMap(o.get("overridden_by")).entrySet()) {
                final Set<String> by = new LinkedHashSet<>();
                for (Object v : asList(e.getValue())) by.add(String.valueOf(v));
                r.overriddenBy.put(String.valueOf(e.getKey()), by);
            }
            for (Map.Entry<?, ?> e : asMap(o.get("shared_with_patch")).entrySet()) {
                if (e.getValue() instanceof Long) r.sharedWithPatch.put(String.valueOf(e.getKey()), (int) (long) (Long) e.getValue());
            }
            for (Map.Entry<?, ?> e : asMap(o.get("extra")).entrySet()) r.extra.put(String.valueOf(e.getKey()), String.valueOf(e.getValue()));
            return r;
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    private static List<?> asList(Object o) { return o instanceof List ? (List<?>) o : Collections.emptyList(); }

    private static Map<?, ?> asMap(Object o) { return o instanceof Map ? (Map<?, ?>) o : Collections.emptyMap(); }

    private static String q(String s) { return ModPackage.Json.quote(s == null ? "" : s); }

    private static String list(List<String> items) {
        final StringBuilder s = new StringBuilder("[");
        for (int i = 0; i < items.size(); ++i) s.append(i == 0 ? "" : ", ").append(q(items.get(i)));
        return s.append(']').toString();
    }

    // --- files ----------------------------------------------------------------------------------------

    private static void writeFile(File file, byte[] bytes) throws IOException {
        final File dir = file.getParentFile();
        if (dir != null && !dir.isDirectory() && !dir.mkdirs()) throw new IOException(t("Couldn't write ") + dir);
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(bytes);
        }
    }

    private static void writeText(File file, String text) throws IOException {
        writeFile(file, text.getBytes(StandardCharsets.UTF_8));
    }

    static void deleteRecursively(File file) {
        final File[] children = file.listFiles();
        if (children != null) for (File child : children) deleteRecursively(child);
        //noinspection ResultOfMethodCallIgnored
        file.delete();
    }

    private static MessageDigest sha1() {
        try {
            return MessageDigest.getInstance("SHA-1");
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }

    static byte[] sha1(byte[] bytes) {
        return sha1().digest(bytes);
    }

    static String hex(byte[] bytes) {
        final StringBuilder s = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) s.append(Character.forDigit((b >> 4) & 15, 16)).append(Character.forDigit(b & 15, 16));
        return s.toString();
    }
}
