package com.shiinobu.basara;

import android.database.Cursor;
import android.graphics.Color;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Translation Patch: Utage's Patch tab in the start screen's look (Look). No Patch, Full Patch Indo, Item
 * Descriptions Only and any other the releases or the phone have, one to choose, then install, update, use
 * or remove it (GamePatch, PatchCatalog). A patch is made from the player's own game file, read or unpacked,
 * into a folder of its own and laid over the game from the next start, so switching between Indonesian and
 * the original Japanese is instant and the game file isn't changed.
 */
final class PatchPage {
    private final LauncherActivity a;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final TextView gameTitle, gameLine;
    private final LinearLayout list, actions, noteBox;
    private final View view;

    private List<PatchCatalog.Choice> choices = new ArrayList<>();
    /** The row chosen in the list (GamePatch ids; "" for No Patch), or null: the one in use. */
    private String selected;
    /** The releases' list once read (null: none yet, or unreachable). */
    private String online;
    /** Written by the list's thread; a failed ask is asked again at the next reload (each return to the page). */
    private volatile boolean onlineDone, onlineFailed;
    private boolean asking;
    private boolean busy;
    private String fileName;

    PatchPage(LauncherActivity activity, Runnable back) {
        a = activity;
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(20), dp(16), dp(20), dp(16));
        // 伝 (to convey): the bundled font subsets have no 翻訳, and a new kanji means making them again
        // (assets/fonts/README.txt).
        page.addView(Look.header(a, Tr.t("Translation Patch"), "伝", v -> back.run()));

        // The game it is made from and the patch in use (Utage's Game tab rows).
        final LinearLayout game = Look.card(a, false);
        game.setGravity(Gravity.TOP);
        final LinearLayout.LayoutParams discParams = new LinearLayout.LayoutParams(dp(24), dp(24));
        discParams.topMargin = dp(2);
        game.addView(new Look.Glyph(a, Look.Glyph.LANGUAGE, Look.GOLD, 1.75f), discParams);
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        gameTitle = Look.bold(a, "", 15, Look.WASHI);
        words.addView(gameTitle);
        gameLine = Look.text(a, "", 12, Look.MUTED);
        words.addView(gameLine);
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        game.addView(words, wordsParams);
        page.addView(game, Ui.matchWidth(dp(12)));

        page.addView(Look.label(a, Tr.t("Patches")), Ui.matchWidth(dp(16)));
        list = new LinearLayout(a);
        list.setOrientation(LinearLayout.VERTICAL);
        page.addView(list, Ui.matchWidth(dp(6)));
        actions = new LinearLayout(a);
        actions.setOrientation(LinearLayout.VERTICAL);
        page.addView(actions, Ui.matchWidth(dp(4)));
        noteBox = new LinearLayout(a);
        noteBox.setOrientation(LinearLayout.VERTICAL);
        page.addView(noteBox, Ui.matchWidth(dp(12)));

        page.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final LinearLayout restart = new LinearLayout(a);
        restart.setGravity(Gravity.CENTER_VERTICAL);
        restart.addView(Look.badge(a, Tr.t("Restart").toUpperCase(Locale.ROOT), Look.GOLD_LIGHT, Color.TRANSPARENT, Look.GOLD));
        final TextView restartText = Look.text(a, Tr.t("A patch chosen here is used when the game starts again."), 12,
                Look.MUTED);
        restartText.setPadding(dp(8), 0, 0, 0);
        restart.addView(restartText, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        page.addView(restart, Ui.matchWidth(dp(20)));
        final TextView project = Look.link(a, Tr.t("The translation on GitHub (DeZer04)"), v -> a.openWeb(PatchCatalog.PROJECT_URL));
        final LinearLayout.LayoutParams projectParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        projectParams.gravity = Gravity.CENTER_HORIZONTAL;
        projectParams.topMargin = dp(6);
        page.addView(project, projectParams);

        final ScrollView scroll = new ScrollView(a);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(page);
        view = scroll;
        reload();
    }

    View view() {
        return view;
    }

    /** A patch is being downloaded, installed or removed: the game must not start. */
    boolean busy() {
        return busy;
    }

    /** Reads the patches again (the phone first, the releases once they answer), then shows them. */
    void reload() {
        final boolean ask = !asking && (online == null || onlineFailed);
        if (ask) asking = true;
        new Thread(() -> {
            final List<PatchCatalog.Choice> local = PatchCatalog.local(a);
            final String name = describeGameFile();
            main.post(() -> show(local, name));
            if (!ask) return;
            String found = null;
            try {
                found = PatchCatalog.fetchOnline(false);
                onlineFailed = false;
            } catch (IOException e) {
                android.util.Log.w("Basara", "patch list unreachable", e);
                onlineFailed = true;
            }
            onlineDone = true;
            final String answer = found;
            final List<PatchCatalog.Choice> withOnline = PatchCatalog.local(a);
            main.post(() -> {
                asking = false;
                if (answer != null) online = answer;
                show(withOnline, name);
            });
        }, "patch-list").start();
    }

    /** Read mode's file name (the content resolver, so off the UI thread), or null when the game is unpacked. */
    private String describeGameFile() {
        final Uri source = AppFiles.gameSource(a);
        if (source == null) return null;
        if ("file".equals(source.getScheme()) && source.getPath() != null) return new File(source.getPath()).getName();
        try (Cursor c = a.getContentResolver().query(source, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (RuntimeException ignored) {
            // the grant is gone: AppFiles.gameProblem says so
        }
        return source.getLastPathSegment();
    }

    private void show(List<PatchCatalog.Choice> found, String name) {
        if (a.isFinishing()) return;
        PatchCatalog.merge(found, online);
        choices = found;
        fileName = name;
        final int[] focus = Look.focusPath(list);
        showGame();
        showPatches();
        Look.restoreFocus(list, focus);
    }

    private void showGame() {
        final PatchCatalog.Choice active = activeChoice();
        gameTitle.setText(active != null ? GamePatch.label(active.installed) : Tr.t("No patch: the original Japanese game"));
        if (!AppFiles.hasGameData(a)) {
            gameLine.setText(Tr.t("Choose your game file first: the patch is made from it."));
        } else if (AppFiles.gameSource(a) != null) {
            gameLine.setText("RBSJ08 · " + Tr.t("made from ") + (fileName != null ? fileName : Tr.t("your game file")));
        } else {
            gameLine.setText("RBSJ08 · " + Tr.t("made from your unpacked game"));
        }
    }

    // --- the patches ---------------------------------------------------------------------------

    /** The patch in use, when it is installed. */
    private PatchCatalog.Choice activeChoice() {
        final String id = a.settings.activePatch();
        for (PatchCatalog.Choice c : choices) if (c.id.equals(id) && c.installed != null) return c;
        return null;
    }

    private String activeId() {
        final PatchCatalog.Choice active = activeChoice();
        return active != null ? active.id : "";
    }

    private PatchCatalog.Choice selectedChoice() {
        final String id = selected != null ? selected : activeId();
        for (PatchCatalog.Choice c : choices) if (c.id.equals(id)) return c;
        return null;
    }

    private void showPatches() {
        list.removeAllViews();
        final String chosen = selected != null ? selected : activeId();
        final boolean noneActive = activeId().isEmpty();
        list.addView(row("", Tr.t("No Patch"), null, Tr.t("The original Japanese game."),
                noneActive ? Tr.t("In use") : null, noneActive ? Look.OK : Look.MUTED, chosen.isEmpty()));
        for (PatchCatalog.Choice c : choices) {
            final String state;
            final int color;
            if (c.installed != null && c.id.equals(activeId())) {
                state = c.installable() ? Tr.t("In use · update ") + c.newest() + Tr.t(" available") : Tr.t("In use");
                color = c.installable() ? Look.GOLD_LIGHT : Look.OK;
            } else if (c.installed != null) {
                state = c.installable() ? Tr.t("Installed · update ") + c.newest() + Tr.t(" available") : Tr.t("Installed");
                color = c.installable() ? Look.GOLD_LIGHT : Look.TEXT2;
            } else if (c.local != null && (c.online == null || !Updater.isNewer(c.online.version, c.local.version))) {
                state = Tr.t("On this phone: ") + c.local.file.getName();
                color = Look.GOLD_LIGHT;
            } else if (c.online != null) {
                state = Tr.t("Download") + (c.online.size > 0 ? " · " + mb(c.online.size) : "");
                color = Look.GOLD_LIGHT;
            } else {
                state = onlineFailed ? Tr.t("Not on this phone; the online list can't be reached")
                        : !onlineDone ? Tr.t("Checking the online list…") : Tr.t("Not available yet");
                color = Look.MUTED;
            }
            final String version = c.installed != null ? c.installed.version : c.newest();
            list.addView(row(c.id, c.name, version, c.description, state, color, c.id.equals(chosen)), Ui.matchWidth(dp(8)));
        }
        showActions();
    }

    /** One patch: a radio mark, its name and version, what it is, and where it stands. */
    private View row(String id, String name, String version, String about, String state, int stateColor, boolean chosen) {
        final LinearLayout card = new LinearLayout(a);
        card.setPadding(dp(14), dp(12), dp(14), dp(12));
        card.setMinimumHeight(dp(Look.TOUCH));
        card.setBackground(Look.touch(a, chosen ? Look.PANEL_HI : Look.PANEL, chosen ? Look.GOLD : Look.BORDER));
        final LinearLayout.LayoutParams markParams = new LinearLayout.LayoutParams(dp(20), dp(20));
        markParams.topMargin = dp(1);
        card.addView(new Look.Radio(a, chosen), markParams);
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout titleLine = new LinearLayout(a);
        titleLine.setGravity(Gravity.CENTER_VERTICAL);
        titleLine.addView(Look.bold(a, name, 15, Look.WASHI),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (version != null && !version.isEmpty()) titleLine.addView(Look.text(a, "v" + version, 12, Look.MUTED));
        words.addView(titleLine);
        if (about != null && !about.isEmpty()) {
            final TextView text = Look.text(a, about, 12, chosen ? Look.TEXT2 : Look.MUTED);
            text.setPadding(0, dp(3), 0, 0);
            words.addView(text);
        }
        if (state != null) {
            final TextView line = Look.bold(a, state, 12, stateColor);
            line.setPadding(0, dp(4), 0, 0);
            words.addView(line);
        }
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        card.addView(words, wordsParams);
        card.setContentDescription(name + (version != null ? " v" + version : "") + ". " + (state != null ? state : ""));
        return Look.focusable(card, v -> {
            if (busy) return;
            selected = id;
            showPatches();
        });
    }

    /** The buttons under the list, for the chosen row. */
    private void showActions() {
        actions.removeAllViews();
        String note = null;
        final boolean ready = AppFiles.gameReady(a);
        final PatchCatalog.Choice c = selectedChoice();
        final String chosen = selected != null ? selected : activeId();
        if (chosen.isEmpty()) {
            if (!activeId().isEmpty()) action(Look.primary(a, Tr.t("Use the Original Game"), v -> run(() -> use(""))));
        } else if (c != null) {
            if (c.installable()) {
                final boolean update = c.installed != null;
                final boolean download = c.local == null || c.online != null && Updater.isNewer(c.online.version, c.local.version);
                // The small update when there is one from the installed version, else the whole patch.
                final PatchCatalog.Online source = PatchCatalog.source(a, c);
                final String label = (update ? Tr.t("Update") : Tr.t("Install"))
                        + (download && source != null && source.size > 0 ? " (" + mb(source.size) + ")" : "");
                final TextView install = Look.primary(a, label, v -> run(() -> install(c, null)));
                if (!ready) install.setAlpha(0.4f);
                action(install);
                if (!ready) note = Tr.t("Choose your game file first: the patch is made from it.");
                else if (c.installed == null) {
                    note = Tr.t("Made from your own game file and kept in the app's folder beside the game; your game "
                            + "file isn't changed. The full patch needs about 2.2 GB there.");
                }
            }
            if (c.installed != null && !c.id.equals(activeId())) {
                final View.OnClickListener use = v -> run(() -> use(c.id));
                action(c.installable() ? Look.outline(a, Tr.t("Use This Patch"), Look.TEXT2, Look.BORDER, use)
                        : Look.primary(a, Tr.t("Use This Patch"), use));
            }
            if (c.installed == null && !c.installable()) {
                note = Tr.t("Not released yet. When you have its .patch file, put it in Download or Basara2Heroes/Patch, "
                        + "or choose it below.");
            }
            if (c.installed != null) action(Look.outline(a, Tr.t("Remove"), Look.ERROR, Look.ERROR_EDGE, v -> run(() -> remove(c))));
        }
        action(Look.outline(a, Tr.t("Choose a .patch File"), Look.GOLD_LIGHT, Look.GOLD, v -> run(this::chooseFile)));
        noteBox.removeAllViews();
        if (note != null) noteBox.addView(Look.hint(a, note), Ui.matchWidth(0));
    }

    private void action(View button) {
        actions.addView(button, Ui.matchWidth(dp(8)));
    }

    /** A button's work, unless a patch is already being worked on. */
    private void run(Runnable work) {
        if (!busy) work.run();
    }

    // --- actions -------------------------------------------------------------------------------

    /** Plays with patch `id` ("" none) from the next start; a game waiting in the background ends. */
    private void use(String id) {
        a.endGame();
        a.settings.setActivePatch(id);
        selected = null;
        reload();
        a.refresh();
    }

    private void remove(PatchCatalog.Choice c) {
        new Sheet(a, Tr.t("Remove ") + c.name + "?",
                Tr.t("Its files are deleted from the app's folder. You can install it again later."))
                .action(Tr.t("Remove"), null, true, true, () -> {
                    a.endGame();
                    busy = true;
                    new Thread(() -> {
                        // Whatever happens, the page answers again: a stuck busy left every patch button dead (Utage).
                        try {
                            GamePatch.remove(a, c.id);
                        } catch (RuntimeException e) {
                            android.util.Log.e("Basara", "could not remove the patch " + c.id, e);
                        }
                        main.post(() -> {
                            busy = false;
                            if (c.id.equals(a.settings.activePatch())) a.settings.setActivePatch("");
                            selected = null;
                            reload();
                            a.refresh();
                            Toast.makeText(a, c.name + Tr.t(" is removed."), Toast.LENGTH_SHORT).show();
                        });
                    }, "patch-remove").start();
                })
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /** A .patch from anywhere on the phone. */
    private void chooseFile() {
        if (!AppFiles.hasFileAccess(a)) {
            new Sheet(a, Tr.t("Allow file access"), Tr.t("To list the folders on this phone."))
                    .step("1", Tr.t("Open Settings"), AppFiles.fileAccessStep())
                    .step("2", Tr.t("Come back"), Tr.t("Then tap the button again."))
                    .action(Tr.t("Open Settings"), null, true, false, a::openFileAccessSettings)
                    .action(Tr.t("Cancel"), null, false, false, null)
                    .show();
            return;
        }
        FileBrowser.showFiles(a, FileBrowser.downloads(), Tr.t("Choose a .patch file"),
                Tr.t("The Wii patch of the Indonesian translation (basara2_wii_id_….patch)."),
                file -> file.getName().toLowerCase(Locale.ROOT).endsWith(".patch"),
                Tr.t("No folders or .patch files here."), file -> new Thread(() -> {
                    try {
                        final GamePatch.Info info = GamePatch.read(file);
                        main.post(() -> confirmFile(info));
                    } catch (IOException e) {
                        main.post(() -> a.message(Tr.t("Can't use this file"), e.getMessage() + "\n\n" + file.getPath(), null));
                    }
                }, "patch-read").start());
    }

    private void confirmFile(GamePatch.Info info) {
        new Sheet(a, info.name + (info.version.isEmpty() ? "" : " v" + info.version),
                info.updateFrom != null
                        ? String.format(Tr.t("An update from v%s: it goes over that version only."), info.updateFrom)
                        : info.description.isEmpty() ? null : info.description)
                .action(Tr.t("Install"), null, true, false, () -> install(null, info))
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /**
     * Installs `choice` (from the phone's .patch, downloading it first when the online one is newer) or the
     * chosen file `file`, then uses it. Shows its progress; Cancel keeps what is done for the next try.
     */
    private void install(PatchCatalog.Choice choice, GamePatch.Info file) {
        if (!AppFiles.gameReady(a)) {
            a.message(Tr.t("Choose your game file first"), Tr.t("The patch is made from your own game file."), null);
            return;
        }
        a.endGame();  // a game in the background reads these files
        final ProgressBar bar = a.progressBar();
        bar.setIndeterminate(true);
        final TextView label = Look.text(a, Tr.t("Starting…"), 14, Look.TEXT2);
        final AtomicBoolean cancel = new AtomicBoolean();
        final String name = choice != null ? choice.name : file.name;
        final Sheet sheet = new Sheet(a, Tr.t("Installing ") + name,
                Tr.t("Keep the app open until it is done. Your game file isn't changed."))
                .view(a.progressBox(bar, label))
                .cancelable(false);
        sheet.actionStay(Tr.t("Cancel"), true, button -> {
            cancel.set(true);
            button.setText(Tr.t("Stopping…"));
            label.setText(Tr.t("Stopping…"));
        });
        sheet.show();
        busy = true;
        a.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new Thread(() -> {
            String failure = null;
            GamePatch.Info info = file;
            try {
                if (info == null) {
                    boolean download = choice.local == null || choice.online != null
                            && Updater.isNewer(choice.online.version, choice.local.version);
                    if (!download && choice.online != null) {
                        main.post(() -> {
                            bar.setIndeterminate(true);
                            label.setText(Tr.t("Checking the patch file…"));
                        });
                        // The same version as the release's: downloaded again unless it is that very file.
                        download = !PatchCatalog.matchesOnline(choice);
                    }
                    info = download ? PatchCatalog.download(a, choice, (done, total) -> main.post(() -> {
                        if (cancel.get()) return;
                        bar.setIndeterminate(total <= 0);
                        if (total > 0) bar.setProgress((int) (done * 1000 / total));
                        label.setText(String.format(Locale.ROOT, Tr.t("Downloading… %d of %d MB"), done >> 20, total >> 20));
                    }), cancel) : choice.local;
                }
                if (info != null && !cancel.get()) {
                    main.post(() -> {
                        bar.setIndeterminate(true);
                        label.setText(Tr.t("Checking your game file…"));
                    });
                    GamePatch.install(a, info, (done, total, files, totalFiles) -> main.post(() -> {
                        if (cancel.get()) return;
                        bar.setIndeterminate(false);
                        bar.setProgress((int) (done * 1000 / Math.max(total, 1)));
                        label.setText(String.format(Locale.ROOT, Tr.t("Installing… %.1f of %.1f GB, %d of %d files"),
                                done / 1e9, total / 1e9, files, totalFiles));
                    }), cancel);
                    if (!cancel.get()) {
                        a.settings.setActivePatch(info.id);
                        // A download was only the way in: the installed copy is what is played.
                        if (PatchCatalog.isDownload(info.file)) {
                            //noinspection ResultOfMethodCallIgnored
                            info.file.delete();
                        }
                    }
                }
            } catch (IOException e) {
                failure = e.getMessage() != null ? e.getMessage() : e.toString();
                android.util.Log.e("Basara", "patch install", e);
            } catch (RuntimeException | Error e) {
                // Any Error too: an uncaught one ended this thread before the post below, and busy stayed on,
                // so every button of the page did nothing until a restart (Utage, 1.0.7.2).
                failure = e.toString();
                android.util.Log.e("Basara", "patch install", e);
            }
            // Which .patch it was, when the player brought it (Download, a picked file): that file may be the fault.
            if (failure != null && info != null && info.file != null && !PatchCatalog.isDownload(info.file)) {
                failure += "\n\n" + String.format(Tr.t("Patch file: %s"), info.file.getPath());
            }
            final String error = failure;
            final GamePatch.Info done = info;
            main.post(() -> {
                busy = false;
                a.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                sheet.dismiss();
                selected = null;
                reload();
                a.refresh();
                if (error != null) {
                    // A damaged or short ISO/RVZ fails at the same file every time: "Install again" only sent players
                    // round (SB3 Utage 2d88d10). Verify Game File says what is wrong with it instead.
                    final boolean image = DamagedFile.readProblem(error);
                    final Sheet failed = new Sheet(a, Tr.t("The patch couldn't be installed"), image ? DamagedFile.explain(error)
                            : error + Tr.t("\n\nWhat was done is kept: Install again carries on from there."));
                    if (image) {
                        failed.action(Tr.t("Verify Game File"), Tr.t("Checks the whole game file and says what is wrong"),
                                true, false, () -> GameCheck.start(a, null));
                        failed.action(Tr.t("Choose Game File"), null, false, false, a::pickDisc);
                    }
                    failed.action(Tr.t("OK"), null, !image, false, null).show();
                } else if (cancel.get()) {
                    Toast.makeText(a, Tr.t("Stopped. Install again to carry on."), Toast.LENGTH_LONG).show();
                } else if (done != null) {
                    Toast.makeText(a, done.name + Tr.t(" is installed and in use."), Toast.LENGTH_LONG).show();
                }
            });
        }, "patch-install").start();
    }

    private static String mb(long bytes) {
        // Decimal, as the release page gives sizes.
        return String.format(Locale.ROOT, "%d MB", Math.max(1, Math.round(bytes / 1e6)));
    }

    private int dp(int value) {
        return Look.dp(a, value);
    }
}
