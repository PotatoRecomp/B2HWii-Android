package com.shiinobu.basara;

import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.function.UnaryOperator;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * A .b2hmod package (tools/b-mod.md, Utage's .sb3umod with CRI AFS archives in place of MT ARC): a zip with
 * mod.json, payload/ (VCDIFFs against the original disc's members or files, or whole new content), textures/ (a
 * Dolphin-style texture pack) and preview.jpg. open() reads and checks the manifest; ModLayer applies it. Plain Java
 * (no org.json: it is a stub off Android), so a PC test harness runs it as it is.
 */
final class ModPackage implements Closeable {
    static final String GAME = GameInfo.ID;
    static final String FORMAT = "b2hmod";
    static final int FORMAT_VERSION = 1;
    static final String ID = "[a-z0-9_-]{1,40}";
    /** The player's language for the messages here (Mods sets it to Tr::t; English on the PC). */
    static volatile UnaryOperator<String> tr = s -> s;

    static String t(String english) { return tr.apply(english); }

    /** One op on an AFS member, or on a whole file (kind "file": member and index unused). */
    static final class Op {
        String member;        // the member's name in the archive's name table, or null
        int index = -1;       // its place in the archive's table, or -1: found by name
        String op;            // afs: patch | replace; file: patch | replace | add
        long srcSize = -1, dstSize = -1;
        String srcSha1, dstSha1;
        String payload;

        /** The member as the manifest names it: "#<index>", else its name in lower case. */
        String key() { return index >= 0 ? "#" + index : member.toLowerCase(Locale.ROOT); }

        /** The member as players and logs see it. */
        String label() { return member != null ? member : "#" + index; }
    }

    static final class Target {
        String path;          // a file of the disc below files/: "linkData.afs", "opening.bnr"
        boolean afs;          // kind "afs"; else "file"
        long origSize = -1;   // the original disc file's size (-1: a new file)
        final List<Op> ops = new ArrayList<>();
    }

    static final class Manifest {
        String id, name, version, author = "", description = "", license = "", appMin = "";
        /** The bases its textures/ names fit ("jp", "<patch id>@<version>"); empty when not said. */
        final List<String> texturesBase = new ArrayList<>();
        boolean basesAny = true;
        final List<String> tested = new ArrayList<>();
        final List<String> requires = new ArrayList<>();
        final List<String> conflicts = new ArrayList<>();
        final List<Target> files = new ArrayList<>();
    }

    final File file;
    final Manifest manifest;
    /** mod.json as written. */
    final String json;
    private final ZipFile zip;

    private ModPackage(File file, ZipFile zip, Manifest manifest, String json) {
        this.file = file;
        this.zip = zip;
        this.manifest = manifest;
        this.json = json;
    }

    /** The package at `file`, its manifest checked; thrown (in the player's language) when it can't be used. */
    static ModPackage open(File file) throws IOException {
        final ZipFile zip;
        try {
            zip = new ZipFile(file);
        } catch (IOException e) {
            throw new IOException(t("Not a mod package (.b2hmod), or it is damaged."));
        }
        try {
            final ZipEntry entry = zip.getEntry("mod.json");
            if (entry == null || entry.getSize() > (4 << 20)) throw new IOException(t("Not a mod package (.b2hmod), or it is damaged."));
            final String json;
            try (InputStream in = zip.getInputStream(entry)) {
                json = new String(readAll(in, 4 << 20), StandardCharsets.UTF_8);
            }
            final Manifest manifest = parse(json);
            for (Target target : manifest.files) {
                for (Op op : target.ops) {
                    if (op.payload != null && zip.getEntry(op.payload) == null) {
                        throw new IOException(t("The mod package is damaged: a file is missing in it.") + " (" + op.payload + ")");
                    }
                }
            }
            return new ModPackage(file, zip, manifest, json);
        } catch (IOException | RuntimeException e) {
            try {
                zip.close();
            } catch (IOException ignored) {
            }
            if (e instanceof IOException) throw (IOException) e;
            throw new IOException(t("The mod package is damaged.") + " (" + e + ")");
        }
    }

    /** A payload's bytes (at most `limit`). */
    byte[] payload(String name, long limit) throws IOException {
        final ZipEntry entry = zip.getEntry(name);
        if (entry == null) throw new IOException(t("The mod package is damaged: a file is missing in it.") + " (" + name + ")");
        try (InputStream in = zip.getInputStream(entry)) {
            return readAll(in, limit);
        }
    }

    /** The image to show in mod lists, or null. */
    byte[] preview() {
        final ZipEntry entry = zip.getEntry("preview.jpg");
        if (entry == null || entry.getSize() > (1 << 20)) return null;
        try (InputStream in = zip.getInputStream(entry)) {
            return readAll(in, 1 << 20);
        } catch (IOException e) {
            return null;
        }
    }

    /** Whether it has a texture pack (textures/...png or .dds). */
    boolean hasTextures() {
        final Enumeration<? extends ZipEntry> entries = zip.entries();
        while (entries.hasMoreElements()) {
            final ZipEntry e = entries.nextElement();
            if (!e.isDirectory() && e.getName().startsWith("textures/")) return true;
        }
        return false;
    }

    /** Unpacks textures/ into `dir` (made; what it held is replaced). Returns the number of files. */
    int extractTextures(File dir) throws IOException {
        int files = 0;
        final Enumeration<? extends ZipEntry> entries = zip.entries();
        while (entries.hasMoreElements()) {
            final ZipEntry e = entries.nextElement();
            final String name = e.getName();
            if (e.isDirectory() || !name.startsWith("textures/")) continue;
            final String rel = name.substring("textures/".length());
            if (rel.isEmpty() || rel.contains("..") || rel.startsWith("/") || rel.contains("\\") || rel.contains(":")) {
                throw new IOException(t("The mod package is damaged.") + " (" + name + ")");
            }
            final File out = new File(dir, rel);
            final File parent = out.getParentFile();
            if (parent != null && !parent.isDirectory() && !parent.mkdirs()) throw new IOException("cannot create " + parent);
            try (InputStream in = zip.getInputStream(e); OutputStream o = new FileOutputStream(out)) {
                final byte[] buffer = new byte[1 << 16];
                for (int n; (n = in.read(buffer)) > 0; ) o.write(buffer, 0, n);
            }
            ++files;
        }
        return files;
    }

    @Override
    public void close() {
        try {
            zip.close();
        } catch (IOException ignored) {
        }
    }

    // --- mod.json -------------------------------------------------------------------------------------

    static Manifest parse(String json) throws IOException {
        final Object root;
        try {
            root = new Json(json).document();
        } catch (IllegalArgumentException e) {
            throw new IOException(t("The mod package is damaged.") + " (mod.json: " + e.getMessage() + ")");
        }
        if (!(root instanceof Map)) throw new IOException(t("The mod package is damaged.") + " (mod.json)");
        final Map<?, ?> o = (Map<?, ?>) root;
        if (!FORMAT.equals(o.get("format"))) throw new IOException(t("Not a mod package (.b2hmod), or it is damaged."));
        final long format = number(o.get("format_version"), -1);
        if (format < 1) throw new IOException(t("The mod package is damaged.") + " (format_version)");
        if (format > FORMAT_VERSION) throw new IOException(t("This mod needs a newer version of the app."));
        if (!GAME.equals(o.get("game"))) {
            throw new IOException(String.format(t("This mod is for another game, not %s (%s)."), GameInfo.TITLE, GAME));
        }
        final Manifest m = new Manifest();
        m.id = string(o.get("id"));
        if (m.id == null || !m.id.matches(ID)) throw new IOException(t("The mod package is damaged.") + " (id)");
        m.name = string(o.get("name"));
        if (m.name == null || m.name.trim().isEmpty()) m.name = m.id;
        m.version = string(o.get("version"));
        if (m.version == null) m.version = "";
        m.author = orEmpty(o.get("author"));
        m.description = orEmpty(o.get("description"));
        m.license = orEmpty(o.get("license"));
        m.appMin = orEmpty(o.get("app_min"));
        // "textures_base": one tag, or a list (Mod Studio writes every base its HD names fit).
        final Object texturesBase = o.get("textures_base");
        if (texturesBase instanceof String && !((String) texturesBase).trim().isEmpty()) {
            m.texturesBase.add(((String) texturesBase).trim());
        }
        for (Object t : list(texturesBase)) if (t instanceof String && !((String) t).trim().isEmpty()) m.texturesBase.add(((String) t).trim());
        final Object bases = o.get("bases");
        if (bases instanceof Map) {
            final Object any = ((Map<?, ?>) bases).get("any");
            m.basesAny = !(any instanceof Boolean) || (Boolean) any;
            for (Object t : list(((Map<?, ?>) bases).get("tested"))) if (t instanceof String) m.tested.add((String) t);
        }
        for (Object r : list(o.get("requires"))) if (r instanceof String && ((String) r).matches(ID)) m.requires.add((String) r);
        for (Object c : list(o.get("conflicts"))) if (c instanceof String && ((String) c).matches(ID)) m.conflicts.add((String) c);
        final Set<String> paths = new HashSet<>();
        for (Object f : list(o.get("files"))) {
            if (!(f instanceof Map)) throw damaged("files");
            final Map<?, ?> fo = (Map<?, ?>) f;
            final Target target = new Target();
            target.path = string(fo.get("path"));
            if (target.path == null || !validPath(target.path)) throw damaged("path");
            if (!paths.add(target.path.toLowerCase(Locale.ROOT))) throw damaged("path twice: " + target.path);
            final String kind = string(fo.get("kind"));
            target.origSize = number(fo.get("orig_size"), -1);
            if ("afs".equals(kind)) {
                target.afs = true;
                if (target.origSize < 0) throw damaged("orig_size");
                final Set<String> keys = new HashSet<>();
                for (Object mo : list(fo.get("members"))) {
                    if (!(mo instanceof Map)) throw damaged("members");
                    final Op op = op((Map<?, ?>) mo, true);
                    if (!keys.add(op.key())) throw damaged("member twice: " + op.label());
                    target.ops.add(op);
                }
                if (target.ops.isEmpty()) throw damaged("no members: " + target.path);
            } else if ("file".equals(kind)) {
                // An archive is changed member by member: a whole new one would be a copy of the game's data.
                if (target.path.toLowerCase(Locale.ROOT).endsWith(".afs")) throw damaged("kind file for " + target.path);
                final Op op = op(fo, false);
                if (!op.op.equals("add") && target.origSize < 0) throw damaged("orig_size");
                op.srcSize = op.op.equals("add") ? -1 : target.origSize;
                target.ops.add(op);
            } else {
                throw damaged("kind");
            }
            m.files.add(target);
        }
        return m;
    }

    private static Op op(Map<?, ?> o, boolean member) throws IOException {
        final Op op = new Op();
        op.op = string(o.get("op"));
        // An AFS keeps its members (the game finds them by place): they are patched or replaced, never added or removed.
        if (op.op == null || !(op.op.equals("patch") || op.op.equals("replace") || (!member && op.op.equals("add")))) {
            throw damaged("op");
        }
        if (member) {
            op.member = string(o.get("member"));
            if (op.member != null && (op.member.isEmpty() || op.member.getBytes(StandardCharsets.ISO_8859_1).length >= 32
                    || !StandardCharsets.ISO_8859_1.newEncoder().canEncode(op.member))) {
                throw damaged("member");
            }
            op.index = (int) number(o.get("index"), -1);
            if (op.index < -1 || (op.member == null && op.index < 0)) throw damaged("member or index");
            op.srcSize = number(o.get("src_size"), -1);
        }
        op.srcSha1 = sha1Hex(o.get("src_sha1"));
        op.dstSha1 = sha1Hex(o.get("dst_sha1"));
        op.dstSize = number(o.get("dst_size"), -1);
        op.payload = string(o.get("payload"));
        final boolean needsSource = !op.op.equals("add");
        final boolean needsResult = !op.op.equals("remove");
        if (needsSource && (op.srcSha1 == null || (member && op.srcSize < 0))) throw damaged("src_sha1");
        if (needsResult && (op.dstSha1 == null || op.dstSize < 0 || op.dstSize > (256L << 20))) throw damaged("dst_sha1");
        if (needsResult && (op.payload == null || op.payload.isEmpty() || op.payload.contains(".."))) throw damaged("payload");
        return op;
    }

    /** A disc file below files/ the layer can hold: the game keeps every file there itself (no folders). */
    private static boolean validPath(String path) {
        return path.matches("[A-Za-z0-9_.-]{1,64}") && !path.startsWith(".");
    }

    private static IOException damaged(String what) {
        return new IOException(t("The mod package is damaged.") + " (mod.json: " + what + ")");
    }

    private static String string(Object o) { return o instanceof String ? (String) o : null; }

    private static String orEmpty(Object o) { return o instanceof String ? (String) o : ""; }

    private static long number(Object o, long fallback) {
        if (o instanceof Long) return (Long) o;
        if (o instanceof Double && (Double) o == Math.rint((Double) o)) return (long) (double) (Double) o;
        return fallback;
    }

    private static List<?> list(Object o) { return o instanceof List ? (List<?>) o : Collections.emptyList(); }

    private static String sha1Hex(Object o) {
        final String s = string(o);
        return s != null && s.matches("[0-9a-fA-F]{40}") ? s.toLowerCase(Locale.ROOT) : null;
    }

    static byte[] readAll(InputStream in, long limit) throws IOException {
        final ByteArrayOutputStream out = new ByteArrayOutputStream();
        final byte[] buffer = new byte[1 << 16];
        long total = 0;
        for (int n; (n = in.read(buffer)) > 0; ) {
            total += n;
            if (total > limit) throw new IOException(t("The mod package is damaged.") + " (too large)");
            out.write(buffer, 0, n);
        }
        return out.toByteArray();
    }

    /** "1.10" > "1.9": numbers compared part by part (text after a part's digits is ignored). */
    static int compareVersions(String a, String b) {
        final String[] x = a.split("\\."), y = b.split("\\.");
        for (int i = 0; i < Math.max(x.length, y.length); ++i) {
            final long p = i < x.length ? leadingNumber(x[i]) : 0, q = i < y.length ? leadingNumber(y[i]) : 0;
            if (p != q) return p < q ? -1 : 1;
        }
        return 0;
    }

    private static long leadingNumber(String part) {
        long v = 0;
        int i = 0;
        while (i < part.length() && Character.isDigit(part.charAt(i)) && i < 15) v = v * 10 + (part.charAt(i++) - '0');
        return v;
    }

    /** A small JSON reader: objects as LinkedHashMap, arrays as List, numbers as Long or Double. */
    static final class Json {
        private final String s;
        private int p;

        Json(String s) { this.s = s; }

        Object document() {
            ws();
            final Object v = value(0);
            ws();
            if (p != s.length()) throw new IllegalArgumentException("text after the end at " + p);
            return v;
        }

        private Object value(int depth) {
            if (depth > 64) throw new IllegalArgumentException("nested too deep");
            if (p >= s.length()) throw new IllegalArgumentException("cut short");
            final char c = s.charAt(p);
            if (c == '{') {
                ++p;
                final Map<String, Object> map = new LinkedHashMap<>();
                ws();
                if (peek('}')) return map;
                while (true) {
                    ws();
                    if (p >= s.length() || s.charAt(p) != '"') throw new IllegalArgumentException("key expected at " + p);
                    final String key = str();
                    ws();
                    expect(':');
                    ws();
                    map.put(key, value(depth + 1));
                    ws();
                    if (peek('}')) return map;
                    expect(',');
                }
            }
            if (c == '[') {
                ++p;
                final List<Object> list = new ArrayList<>();
                ws();
                if (peek(']')) return list;
                while (true) {
                    ws();
                    list.add(value(depth + 1));
                    ws();
                    if (peek(']')) return list;
                    expect(',');
                }
            }
            if (c == '"') return str();
            if (s.startsWith("true", p)) { p += 4; return Boolean.TRUE; }
            if (s.startsWith("false", p)) { p += 5; return Boolean.FALSE; }
            if (s.startsWith("null", p)) { p += 4; return null; }
            final int start = p;
            if (c == '-') ++p;
            while (p < s.length() && "0123456789+-.eE".indexOf(s.charAt(p)) >= 0) ++p;
            final String n = s.substring(start, p);
            if (n.isEmpty() || n.equals("-")) throw new IllegalArgumentException("value expected at " + start);
            try {
                if (n.matches("-?\\d{1,18}")) return Long.parseLong(n);
                return Double.parseDouble(n);
            } catch (NumberFormatException e) {
                throw new IllegalArgumentException("bad number at " + start);
            }
        }

        private String str() {
            ++p;  // the quote
            final StringBuilder out = new StringBuilder();
            while (true) {
                if (p >= s.length()) throw new IllegalArgumentException("string cut short");
                final char c = s.charAt(p++);
                if (c == '"') return out.toString();
                if (c != '\\') {
                    out.append(c);
                    continue;
                }
                if (p >= s.length()) throw new IllegalArgumentException("string cut short");
                final char e = s.charAt(p++);
                switch (e) {
                    case '"': out.append('"'); break;
                    case '\\': out.append('\\'); break;
                    case '/': out.append('/'); break;
                    case 'b': out.append('\b'); break;
                    case 'f': out.append('\f'); break;
                    case 'n': out.append('\n'); break;
                    case 'r': out.append('\r'); break;
                    case 't': out.append('\t'); break;
                    case 'u':
                        if (p + 4 > s.length()) throw new IllegalArgumentException("bad escape");
                        try {
                            out.append((char) Integer.parseInt(s.substring(p, p + 4), 16));
                        } catch (NumberFormatException ex) {
                            throw new IllegalArgumentException("bad escape");
                        }
                        p += 4;
                        break;
                    default: throw new IllegalArgumentException("bad escape");
                }
            }
        }

        private void ws() {
            while (p < s.length() && (s.charAt(p) == ' ' || s.charAt(p) == '\n' || s.charAt(p) == '\r'
                    || s.charAt(p) == '\t' || s.charAt(p) == '﻿')) ++p;
        }

        private boolean peek(char c) {
            if (p < s.length() && s.charAt(p) == c) {
                ++p;
                return true;
            }
            return false;
        }

        private void expect(char c) {
            if (!peek(c)) throw new IllegalArgumentException("'" + c + "' expected at " + p);
        }

        /** `value` as JSON text (strings escaped), for the files ModLayer writes. */
        static String quote(String value) {
            final StringBuilder out = new StringBuilder("\"");
            for (int i = 0; i < value.length(); ++i) {
                final char c = value.charAt(i);
                if (c == '"' || c == '\\') out.append('\\').append(c);
                else if (c < 0x20) out.append(String.format(Locale.ROOT, "\\u%04x", (int) c));
                else out.append(c);
            }
            return out.append('"').toString();
        }
    }
}
