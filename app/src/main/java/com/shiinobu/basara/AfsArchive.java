package com.shiinobu.basara;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;

/**
 * The game's CRI AFS archives (linkData.afs 944 MB, linkDt01.afs 1.4 GB, linkDt02.afs) as the mods see them: the
 * table, the member names, and a new layout with some members replaced, written as a piece map for the runtime
 * (dvd.cpp ApplyPieceMaps) instead of a new archive: the members the mods make, the new table and a few lines that
 * say which bytes come from where. The mods' container adapter, beside Utage's MT ARC one (ArcFile there).
 *
 * The layout follows what the game reads, as the translation patch's tools found (F:/basara_work/wii/tools/wii_afs.py,
 * checked in Dolphin): the CRI loader ignores the table's offsets, starts at the first member and adds each member's
 * size rounded up to 0x800, so every member after a resized one moves; the name table follows the last member, and
 * the archive's .alg file (one line: "path start end") names where it starts. The disc's archives and the patch's
 * rebuilt ones are laid out that way. Plain Java (no Android types), so a PC harness can run it.
 *
 * AFS: "AFS\0", u32 count, count x (u32 offset, u32 size), u32 name table offset, u32 name table size, zeros up to the
 * first member; the name table holds 48 bytes a member: the name (32, NUL-padded), then 16 bytes CRI's tools call
 * date and size. All little-endian. The name table moves as it is, as the patch's tools move it: in the disc's
 * linkData.afs its last field matches the member's size for only 346 of 14,241 members, so it is not what the loader
 * reads, and the patched game plays with the table unchanged.
 */
final class AfsArchive {
    static final int ALIGN = 0x800;
    private static final int NAME_ENTRY = 48, NAME_SIZE = 32;
    private static final int MAX_COUNT = 1 << 20;

    /** Random access to a game file: the disc's, or the patch's when it has one (GamePatch.Originals). */
    interface Reader {
        long size() throws IOException;

        void read(long offset, byte[] buffer, int length) throws IOException;
    }

    final long fileSize;
    final int count;
    final long[] offsets, sizes;
    final long nameTableOffset, nameTableSize;
    /** The bytes before the first member (magic, table, padding). */
    final byte[] head;
    /** From the name table to the end of the file (the table and the padding after it); empty when there is none. */
    final byte[] tail;

    private AfsArchive(long fileSize, int count, long[] offsets, long[] sizes, long nameTableOffset, long nameTableSize,
                       byte[] head, byte[] tail) {
        this.fileSize = fileSize;
        this.count = count;
        this.offsets = offsets;
        this.sizes = sizes;
        this.nameTableOffset = nameTableOffset;
        this.nameTableSize = nameTableSize;
        this.head = head;
        this.tail = tail;
    }

    /** The archive `reader` holds, its table checked; thrown (`name` in the message) when it isn't a sound AFS. */
    static AfsArchive read(Reader reader, String name) throws IOException {
        final long length = reader.size();
        final IOException broken = new IOException(String.format(Locale.ROOT, ModPackage.t("Your game's %s is damaged."), name));
        if (length < 16 || length > 0xFFFFFFFFL) throw broken;
        final byte[] start = new byte[8];
        reader.read(0, start, 8);
        final long count = le32(start, 4);
        if (start[0] != 'A' || start[1] != 'F' || start[2] != 'S' || start[3] != 0 || count <= 0 || count > MAX_COUNT
                || 16 + 8 * count > length) {
            throw broken;
        }
        final int n = (int) count;
        final byte[] table = new byte[8 * n + 8];
        reader.read(8, table, table.length);
        final long[] offsets = new long[n], sizes = new long[n];
        for (int i = 0; i < n; ++i) {
            offsets[i] = le32(table, 8 * i);
            sizes[i] = le32(table, 8 * i + 4);
            if (offsets[i] + sizes[i] > length) throw broken;
        }
        final long nameTableOffset = le32(table, 8 * n), nameTableSize = le32(table, 8 * n + 4);
        if (offsets[0] < 16 + 8L * n || offsets[0] > (64L << 20)) throw broken;
        final byte[] head = new byte[(int) offsets[0]];
        reader.read(0, head, head.length);
        byte[] tail = new byte[0];
        if (nameTableOffset != 0 || nameTableSize != 0) {
            if (nameTableOffset < offsets[0] || nameTableOffset + nameTableSize > length || length - nameTableOffset > (64L << 20)) {
                throw broken;
            }
            tail = new byte[(int) (length - nameTableOffset)];
            reader.read(nameTableOffset, tail, tail.length);
        }
        return new AfsArchive(length, n, offsets, sizes, nameTableOffset, nameTableSize, head, tail);
    }

    /** Member `i`'s name from the name table ("" without one). */
    String name(int i) {
        if (nameTableSize < (long) NAME_ENTRY * count || i < 0 || i >= count) return "";
        final int at = i * NAME_ENTRY;
        int end = at;
        while (end < at + NAME_SIZE && tail[end] != 0) ++end;
        return new String(tail, at, end - at, StandardCharsets.ISO_8859_1);
    }

    /** The member named `name` (case ignored): its index, -1 when none has it, -2 when several do. */
    int indexOf(String name) {
        int found = -1;
        for (int i = 0; i < count; ++i) {
            if (!name(i).equalsIgnoreCase(name)) continue;
            if (found >= 0) return -2;
            found = i;
        }
        return found;
    }

    /** Whether the members are laid out as the loader reads them: each right after the one before, 0x800 aligned. */
    boolean contiguous() {
        long pos = offsets[0];
        for (int i = 0; i < count; ++i) {
            if (offsets[i] != pos) return false;
            pos += align(sizes[i]);
        }
        return nameTableSize == 0 || nameTableOffset == pos;
    }

    static long align(long size) {
        return (size + ALIGN - 1) / ALIGN * ALIGN;
    }

    // --- the new layout -------------------------------------------------------------------------------

    /** One run of bytes of the new archive: from the archive it goes over (file null), or from a file of the layer. */
    static final class Piece {
        final long start, length, offset;
        final String file;  // relative to the map's folder, or null: the base archive

        Piece(long start, long length, String file, long offset) {
            this.start = start;
            this.length = length;
            this.file = file;
            this.offset = offset;
        }
    }

    /** The archive with some members replaced. */
    final class Layout {
        final long[] newOffsets = new long[count], newSizes = new long[count];
        /** Where the member data ends: the name table's offset, and the .alg file's end. */
        final long end;
        final long size;

        private Layout(Map<Integer, Long> replaced) {
            long pos = offsets[0];
            for (int i = 0; i < count; ++i) {
                final Long size = replaced.get(i);
                newOffsets[i] = pos;
                newSizes[i] = size != null ? size : sizes[i];
                pos += align(newSizes[i]);
            }
            end = pos;
            size = end + tail.length;
        }

        /** The table area with the new offsets and sizes (and the name table's new offset). */
        byte[] head() {
            final byte[] out = head.clone();
            for (int i = 0; i < count; ++i) {
                put32(out, 8 + 8 * i, newOffsets[i]);
                put32(out, 12 + 8 * i, newSizes[i]);
            }
            put32(out, 8 + 8 * count, tail.length > 0 ? end : 0);
            put32(out, 12 + 8 * count, nameTableSize);
            return out;
        }

    }

    /** The layout with `replaced` (member index -> its new size). */
    Layout layout(Map<Integer, Long> replaced) {
        return new Layout(replaced);
    }

    /**
     * Writes the layout of `replaced` (index -> the layer's file holding the new member, relative to `mapDir`) into
     * `mapDir`: <dir>/head.bin (the new table) and <archive>.map, which dvd.cpp reads (base_size, size, piece lines;
     * also lines for files that go with it). Returns the layout.
     */
    Layout writeMap(File mapDir, String archive, String dir, Map<Integer, String> replaced, Map<Integer, Long> replacedSizes,
                    Map<String, String> also) throws IOException {
        final Layout layout = layout(replacedSizes);
        if (layout.size > 0xFFFFFFFFL) {
            throw new IOException(String.format(Locale.ROOT, ModPackage.t("The mods make %s larger than 4 GB."), archive));
        }
        final List<Piece> pieces = new ArrayList<>();
        writeFile(new File(new File(mapDir, dir), "head.bin"), layout.head());
        pieces.add(new Piece(0, head.length, dir + "/head.bin", 0));
        final TreeMap<Integer, String> files = new TreeMap<>(replaced);
        for (int i = 0; i < count; ++i) {
            final long length = layout.newSizes[i];
            if (length == 0) continue;
            final String file = files.get(i);
            if (file != null) {
                pieces.add(new Piece(layout.newOffsets[i], length, file, 0));
                continue;
            }
            // Runs of untouched members that sit as far apart in the base as in the new layout are one piece (the
            // padding between them comes along from the base).
            final Piece last = pieces.get(pieces.size() - 1);
            if (last.file == null && last.offset + (layout.newOffsets[i] - last.start) == offsets[i]) {
                pieces.set(pieces.size() - 1, new Piece(last.start, layout.newOffsets[i] + length - last.start, null, last.offset));
            } else {
                pieces.add(new Piece(layout.newOffsets[i], length, null, offsets[i]));
            }
        }
        if (tail.length > 0) pieces.add(new Piece(layout.end, tail.length, null, nameTableOffset));
        final StringBuilder map = new StringBuilder();
        map.append("# ").append(archive).append(" with the members of the mods in this layer (ModLayer.java), read by\n")
                .append("# the runtime's dvd.cpp (ApplyPieceMaps). Offsets and sizes in bytes.\n");
        map.append("base_size ").append(fileSize).append('\n');
        map.append("size ").append(layout.size).append('\n');
        for (Piece p : pieces) {
            map.append("piece ").append(p.start).append(' ').append(p.length);
            if (p.file == null) map.append(" base ").append(p.offset).append('\n');
            else map.append(" file ").append(p.offset).append(' ').append(p.file).append('\n');
        }
        if (also != null) {
            for (Map.Entry<String, String> e : also.entrySet()) map.append("also ").append(e.getKey()).append(' ').append(e.getValue()).append('\n');
        }
        writeFile(new File(mapDir, archive + ".map"), map.toString().getBytes(StandardCharsets.UTF_8));
        return layout;
    }

    /**
     * The .alg file for a new layout: the base's one line ("<path> <start> <end>") with the member data's new end,
     * as the translation patch's tools write it; null when `alg` isn't such a line.
     */
    static byte[] alg(byte[] alg, long end) {
        final String text = new String(alg, StandardCharsets.ISO_8859_1);
        final String line = text.replaceAll("[\r\n]+$", "");
        final int last = line.lastIndexOf(' ');
        final int before = last > 0 ? line.lastIndexOf(' ', last - 1) : -1;
        if (before <= 0 || !line.substring(last + 1).matches("\\d+") || !line.substring(before + 1, last).matches("\\d+")) {
            return null;
        }
        final String eol = text.substring(line.length());
        return (line.substring(0, last + 1) + end + (eol.isEmpty() ? "\r\n" : eol)).getBytes(StandardCharsets.ISO_8859_1);
    }

    // --- bytes ----------------------------------------------------------------------------------------

    static long le32(byte[] b, int at) {
        return (b[at] & 0xFFL) | (b[at + 1] & 0xFFL) << 8 | (b[at + 2] & 0xFFL) << 16 | (b[at + 3] & 0xFFL) << 24;
    }

    private static void put32(byte[] b, int at, long value) {
        b[at] = (byte) value;
        b[at + 1] = (byte) (value >>> 8);
        b[at + 2] = (byte) (value >>> 16);
        b[at + 3] = (byte) (value >>> 24);
    }

    private static void writeFile(File file, byte[] bytes) throws IOException {
        final File dir = file.getParentFile();
        if (dir != null && !dir.isDirectory() && !dir.mkdirs()) throw new IOException(ModPackage.t("Couldn't write ") + dir);
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(bytes);
        }
    }
}
