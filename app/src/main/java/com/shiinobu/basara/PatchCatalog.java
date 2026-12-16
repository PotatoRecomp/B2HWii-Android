package com.shiinobu.basara;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Where the launcher's patches come from: the translation's releases on GitHub and .patch files on the phone
 * (Basara2Heroes/Patch, Download), as Utage's PatchCatalog. One Choice per patch id, in the list's order: Full
 * Patch Indo and Item Descriptions Only always, any other found after them.
 *
 * The online list is the translation project's releases (the GitHub API's list, newest first), which already
 * carry the Dolphin patches this app installs: a release tagged "wii-v<version>" with
 * basara2_wii_id_v<version>.patch (the full patch), basara2_wii_id_v<version>_deskripsi_item.patch (Item
 * Descriptions Only) and small updates basara2_wii_id_v<from>_to_v<version>[_deskripsi_item].patch. Each
 * asset's SHA-256 is its "digest". A release needs nothing more to reach the app.
 */
final class PatchCatalog {
    /** The translation project (DeZer04), where the Wii patches are released. */
    static final String REPO = "DeZer04/sengoku-basara-2-heroes-id";
    static final String PROJECT_URL = "https://github.com/" + REPO;
    private static final String RELEASES_URL = "https://api.github.com/repos/" + REPO + "/releases?per_page=30";
    /** A download's file name in Basara2Heroes/Patch; one the player put there keeps its own. */
    private static final String DOWNLOAD_PREFIX = "b2h-";

    /** One patch in the launcher's list: what is installed, what can be downloaded, what is on the phone. */
    static final class Choice {
        final String id;
        String name, description;
        GamePatch.Info installed;
        GamePatch.Info local;      // a .patch on the phone
        Online online;             // the newest release's file

        Choice(String id, String name, String description) {
            this.id = id;
            this.name = name;
            this.description = description;
        }

        /** The newest version there is to install (on the phone or online), or null. */
        String newest() {
            final String l = local != null ? local.version : null, o = online != null ? online.version : null;
            if (l == null) return o;
            if (o == null) return l;
            return Updater.isNewer(o, l) ? o : l;
        }

        /** Something newer than what is installed (or anything, when nothing is). */
        boolean installable() {
            final String newest = newest();
            return newest != null && (installed == null || Updater.isNewer(newest, installed.version));
        }
    }

    static final class Online {
        String version, url, sha256;
        long size;
        String from;  // an update: the version it goes over
        /** Small updates to this version, each from one older version. */
        final List<Online> updates = new ArrayList<>();
    }

    private PatchCatalog() {}

    /** The list as known without the network: installed patches and .patch files on the phone. */
    static List<Choice> local(Context context) {
        final Map<String, Choice> choices = new LinkedHashMap<>();
        for (String id : new String[] {GamePatch.FULL, GamePatch.DESC}) {
            choices.put(id, new Choice(id, GamePatch.defaultName(id), GamePatch.defaultDescription(id)));
        }
        for (File file : patchFiles()) {
            try {
                final GamePatch.Info info = GamePatch.read(file);
                if (info.updateFrom != null) continue;  // an update is not a patch of its own (download() gets it)
                final Choice choice = choice(choices, info.id, info.name, info.description);
                if (choice.local == null || Updater.isNewer(info.version, choice.local.version)) choice.local = info;
            } catch (IOException ignored) {
                // not a patch for this game, or not whole yet (still downloading)
            }
        }
        for (GamePatch.Info info : GamePatch.installedAll(context)) {
            choice(choices, info.id, info.name, info.description).installed = info;
        }
        return new ArrayList<>(choices.values());
    }

    private static Choice choice(Map<String, Choice> choices, String id, String name, String description) {
        Choice choice = choices.get(id);
        if (choice == null) {
            choice = new Choice(id, name, description);
            choices.put(id, choice);
        }
        return choice;
    }

    /** The .patch files in Basara2Heroes/Patch and Download (not their subfolders). */
    static List<File> patchFiles() {
        final List<File> files = new ArrayList<>();
        for (File dir : new File[] {AppFiles.homeSub("Patch"), FileBrowser.downloads()}) {
            final File[] found = dir != null ? dir.listFiles((d, name) -> name.toLowerCase(Locale.ROOT).endsWith(".patch")) : null;
            if (found != null) for (File file : found) if (file.isFile()) files.add(file);
        }
        return files;
    }

    /** The last answer, for the start screen and the patch page alike: GitHub allows 60 unsigned asks an hour. */
    private static String lastOnline;
    private static long lastOnlineAt;

    /**
     * The online list's text (network; off the UI thread), or null when there is none (404). Thrown when it
     * can't be reached. `fresh` false takes an answer of the last 10 minutes when there is one.
     */
    static String fetchOnline(boolean fresh) throws IOException {
        synchronized (PatchCatalog.class) {
            if (!fresh && lastOnline != null && android.os.SystemClock.elapsedRealtime() - lastOnlineAt < 10 * 60_000L) {
                return lastOnline;
            }
        }
        final HttpURLConnection connection = Updater.open(Updater.debugProperty("debug.basara.patch_releases_url", RELEASES_URL));
        connection.setRequestProperty("Accept", "application/vnd.github+json");
        try {
            final int code = connection.getResponseCode();
            if (code == HttpURLConnection.HTTP_NOT_FOUND) return null;
            if (code != HttpURLConnection.HTTP_OK) throw new IOException(Tr.t("The patch list answered ") + code);
            final String text = Updater.readAll(connection.getInputStream());
            synchronized (PatchCatalog.class) {
                lastOnline = text;
                lastOnlineAt = android.os.SystemClock.elapsedRealtime();
            }
            return text;
        } finally {
            connection.disconnect();
        }
    }

    /** Adds the releases (fetchOnline's text) to `choices`, the newest per patch; a list that can't be read adds nothing. */
    static void merge(List<Choice> choices, String json) {
        if (json == null) return;
        try {
            final JSONArray releases = new JSONArray(json);
            final Pattern tag = Pattern.compile("^wii-v([0-9][0-9.]*)$");
            for (int r = 0; r < releases.length(); ++r) {
                final JSONObject release = releases.optJSONObject(r);
                if (release == null || release.optBoolean("draft", false)) continue;
                final Matcher tagged = tag.matcher(release.optString("tag_name", ""));
                if (!tagged.matches()) continue;
                final String version = tagged.group(1);
                final String v = Pattern.quote(version);
                final Pattern whole = Pattern.compile("^basara2_wii_id_v" + v + "(_deskripsi_item)?\\.patch$");
                final Pattern update = Pattern.compile("^basara2_wii_id_v([0-9][0-9.]*)_to_v" + v + "(_deskripsi_item)?\\.patch$");
                final Map<String, Online> found = new LinkedHashMap<>();
                final List<Object[]> updates = new ArrayList<>();
                final JSONArray assets = release.optJSONArray("assets");
                for (int i = 0; assets != null && i < assets.length(); ++i) {
                    final JSONObject asset = assets.optJSONObject(i);
                    if (asset == null) continue;
                    final String name = asset.optString("name", "");
                    final Online online = new Online();
                    online.version = version;
                    online.url = asset.optString("browser_download_url", "");
                    online.size = asset.optLong("size");
                    final String digest = asset.optString("digest", "");
                    online.sha256 = digest.startsWith("sha256:") ? digest.substring(7) : null;
                    if (online.url.isEmpty()) continue;
                    final Matcher w = whole.matcher(name), u = update.matcher(name);
                    if (w.matches()) {
                        found.put(w.group(1) != null ? GamePatch.DESC : GamePatch.FULL, online);
                    } else if (u.matches()) {
                        online.from = u.group(1);
                        updates.add(new Object[] {u.group(2) != null ? GamePatch.DESC : GamePatch.FULL, online});
                    }
                }
                for (Map.Entry<String, Online> entry : found.entrySet()) {
                    Choice choice = null;
                    for (Choice c : choices) if (c.id.equals(entry.getKey())) choice = c;
                    if (choice == null) {
                        choice = new Choice(entry.getKey(), GamePatch.defaultName(entry.getKey()),
                                GamePatch.defaultDescription(entry.getKey()));
                        choices.add(choice);
                    }
                    if (choice.online != null && !Updater.isNewer(version, choice.online.version)) continue;
                    for (Object[] u : updates) if (u[0].equals(entry.getKey())) entry.getValue().updates.add((Online) u[1]);
                    choice.online = entry.getValue();
                }
            }
        } catch (org.json.JSONException ignored) {
            // a list this version can't read: the patches on the phone still show
        }
    }

    /**
     * Downloads `choice`'s online patch to Basara2Heroes/Patch (going on from a stopped download), checks it
     * and returns it read. Off the UI thread; returns null when `cancel` was set.
     */
    static GamePatch.Info download(Context context, Choice choice, Updater.Progress progress, AtomicBoolean cancel)
            throws IOException {
        final Online online = source(context, choice);
        if (online == null) throw new IOException(Tr.t("Not available yet"));
        final File dir = AppFiles.homeSub("Patch");
        if (dir == null) throw new IOException(Tr.t("Allow file access first."));
        final String version = online.version + (online.from != null ? "-from-" + online.from : "");
        final File file = new File(dir, DOWNLOAD_PREFIX + choice.id + "-" + version.replaceAll("[^0-9A-Za-z._-]", "_") + ".patch");
        final File part = new File(dir, file.getName() + ".part");
        if (online.size > 0 && dir.getUsableSpace() < online.size - part.length() + (32L << 20)) {
            throw new IOException(String.format(Locale.ROOT, Tr.t("Not enough space: the download needs %.0f MB, %.0f MB is free."),
                    online.size / 1e6, dir.getUsableSpace() / 1e6));
        }
        long have = part.isFile() ? part.length() : 0;
        if (online.size > 0 && have > online.size) {
            //noinspection ResultOfMethodCallIgnored
            part.delete();
            have = 0;
        }
        final HttpURLConnection connection = Updater.open(online.url);
        try {
            if (have > 0) connection.setRequestProperty("Range", "bytes=" + have + "-");
            final int code = connection.getResponseCode();
            if (code == HttpURLConnection.HTTP_OK) {
                have = 0;  // the server sends it from the start
            } else if (code != HttpURLConnection.HTTP_PARTIAL) {
                throw new IOException(Tr.t("The download answered ") + code);
            }
            final long total = online.size > 0 ? online.size : have + connection.getContentLengthLong();
            try (InputStream in = connection.getInputStream(); OutputStream out = new FileOutputStream(part, have > 0)) {
                final byte[] buffer = new byte[1 << 16];
                long done = have;
                for (int n; (n = in.read(buffer)) > 0; ) {
                    if (cancel.get()) return null;
                    out.write(buffer, 0, n);
                    done += n;
                    progress.update(done, total);
                }
            }
        } finally {
            connection.disconnect();
        }
        if (online.size > 0 && part.length() != online.size) throw new IOException(Tr.t("The download stopped. Try again."));
        if (online.sha256 != null && !online.sha256.isEmpty() && !online.sha256.equalsIgnoreCase(sha256(part))) {
            //noinspection ResultOfMethodCallIgnored
            part.delete();
            throw new IOException(Tr.t("The download is damaged. Try again."));
        }
        //noinspection ResultOfMethodCallIgnored
        file.delete();
        if (!part.renameTo(file)) throw new IOException(Tr.t("Couldn't write ") + file);
        return GamePatch.read(file);
    }

    /**
     * What a download of `choice` fetches: the small update when the release has one from the version on the
     * phone (installed, or the one an update that stopped half way was going over), else the whole patch.
     * Null: nothing online.
     */
    static Online source(Context context, Choice choice) {
        final Online online = choice.online;
        if (online == null) return null;
        final String base = GamePatch.updateBase(context, choice.id);
        if (base != null) {
            for (Online update : online.updates) if (update.from.equals(base)) return update;
        }
        return online;
    }

    /**
     * Whether the .patch on the phone can stand in for the release's file: anything but the same version can
     * (an older one is downloaded over anyway, a newer one is a test build), the same version only when it is
     * that file (size and SHA-256). A copy downloaded some other way (a browser, a download manager) can come
     * out damaged in the middle with both ends whole, and this format has no end mark to tell. Off the UI
     * thread: it reads the whole file.
     */
    static boolean matchesOnline(Choice choice) throws IOException {
        final Online online = choice.online;
        if (online == null || choice.local == null || online.sha256 == null || online.sha256.isEmpty()
                || !online.version.equals(choice.local.version)) {
            return true;
        }
        final File file = choice.local.file;
        if (online.size > 0 && file.length() != online.size) return false;
        return online.sha256.equalsIgnoreCase(sha256(file));
    }

    private static String sha256(File file) throws IOException {
        final MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 unavailable");
        }
        try (InputStream in = new java.io.FileInputStream(file)) {
            final byte[] buffer = new byte[1 << 16];
            for (int n; (n = in.read(buffer)) > 0; ) digest.update(buffer, 0, n);
        }
        final StringBuilder hex = new StringBuilder();
        for (byte b : digest.digest()) hex.append(String.format(Locale.ROOT, "%02x", b));
        return hex.toString();
    }

    /** A downloaded .patch (in Basara2Heroes/Patch) once it is installed: the installed copy is what counts. */
    static boolean isDownload(File file) {
        final File dir = AppFiles.homeSub("Patch");
        return dir != null && dir.equals(file.getParentFile()) && file.getName().startsWith(DOWNLOAD_PREFIX);
    }

    /**
     * The newer version of patch `id` (the one in use) that the releases (`json`) or the phone have, or null:
     * the start screen says so under its card. Off the UI thread: it reads the .patch files' headers.
     */
    static String updateFor(Context context, String id, String json) {
        if (id == null || id.isEmpty()) return null;
        final List<Choice> choices = local(context);
        merge(choices, json);
        for (Choice c : choices) if (c.id.equals(id) && c.installed != null && c.installable()) return c.newest();
        return null;
    }
}
