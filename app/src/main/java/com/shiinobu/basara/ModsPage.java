package com.shiinobu.basara;

import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Mods: Utage's Mods tab in the start screen's look (Look), reached from the Textures and Mods tile. The installed
 * mods (Mods, tools/b-mod.md), ticked and ordered (the higher one wins), each with what may keep it from
 * working; the .b2hmod packages found in Download and <home>/Mods to install; a .b2hmod chosen anywhere; the way to
 * the texture mods. Also the step before the game that builds the ticked mods' layer (prepare). Utage's online list
 * of mods is not here: B2H has no catalogue of mods to read yet.
 */
final class ModsPage {
    private final LauncherActivity a;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final LinearLayout list, available, actions;
    private final TextView note;
    private final View view;
    private boolean busy;

    /** Packages on the phone not installed (or newer), read off the UI thread: file -> manifest. */
    private Map<File, ModPackage.Manifest> local = new LinkedHashMap<>();

    ModsPage(LauncherActivity activity, Runnable back) {
        a = activity;
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(20), dp(16), dp(20), dp(16));
        // 絵 (picture), the Textures tab's: the bundled font subsets hold only the kanji the app draws already
        // (assets/fonts/README.txt).
        page.addView(Look.header(a, Tr.t("Mods"), "絵", v -> back.run()));
        note = Look.text(a, "", 13, Look.TEXT2);
        page.addView(note, Ui.matchWidth(dp(12)));

        page.addView(Look.label(a, Tr.t("Installed")), Ui.matchWidth(dp(16)));
        list = new LinearLayout(a);
        list.setOrientation(LinearLayout.VERTICAL);
        page.addView(list, Ui.matchWidth(dp(6)));
        available = new LinearLayout(a);
        available.setOrientation(LinearLayout.VERTICAL);
        page.addView(available, Ui.matchWidth(0));
        actions = new LinearLayout(a);
        actions.setOrientation(LinearLayout.VERTICAL);
        page.addView(actions, Ui.matchWidth(dp(12)));

        page.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final LinearLayout restart = new LinearLayout(a);
        restart.setGravity(Gravity.CENTER_VERTICAL);
        restart.addView(Look.badge(a, Tr.t("Restart").toUpperCase(Locale.ROOT), Look.GOLD_LIGHT, Color.TRANSPARENT, Look.GOLD));
        final TextView restartText = Look.text(a, Tr.t("A change here is used when the game starts again."), 12, Look.MUTED);
        restartText.setPadding(dp(8), 0, 0, 0);
        restart.addView(restartText, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        page.addView(restart, Ui.matchWidth(dp(20)));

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

    /** A mod is being installed or removed: the game must not start. */
    boolean busy() {
        return busy;
    }

    /** Reads the packages on the phone (off the UI thread), then draws the page. */
    void reload() {
        if (!AppFiles.hasFileAccess(a)) {
            show();
            return;
        }
        new Thread(() -> {
            final Map<File, ModPackage.Manifest> found = new LinkedHashMap<>();
            for (File file : Mods.packageFiles()) {
                try {
                    found.put(file, Mods.read(file));
                } catch (IOException ignored) {
                    // not a package, or still downloading
                }
            }
            main.post(() -> {
                local = found;
                show();
            });
        }, "mods-list").start();
    }

    void show() {
        if (a.isFinishing()) return;
        final int[] focus = Look.focusPath(list);
        list.removeAllViews();
        available.removeAllViews();
        actions.removeAllViews();
        if (!AppFiles.hasFileAccess(a)) {
            note.setText(Tr.t("Mods need \"All files access\" for this app: they are kept in ") + AppFiles.HOME + "/Mods.");
            note.setTextColor(Look.ERROR);
            return;
        }
        note.setTextColor(Look.TEXT2);
        note.setText(Tr.t("Characters, textures and text made by players. Tick the ones to play and put them in order: "
                + "the higher one wins when two change the same part. They are laid over your game and the patch in "
                + "use when the game starts; your game file isn't changed."));
        final Mods.Plan plan = Mods.plan(a, a.settings);
        final Map<String, List<String>> warnings = Mods.warnings(a, plan);
        if (plan.entries.isEmpty()) {
            list.addView(Look.text(a, Tr.t("No mods installed yet."), 13, Look.MUTED), Ui.matchWidth(dp(4)));
        }
        for (int i = 0; i < plan.entries.size(); ++i) {
            list.addView(modRow(plan.entries, i, warnings.get(plan.entries.get(i).mod.id)), Ui.matchWidth(dp(8)));
        }
        showAvailable(plan);
        action(Look.outline(a, Tr.t("Choose a .b2hmod File"), Look.GOLD_LIGHT, Look.GOLD, v -> run(this::chooseFile)));
        action(Look.outline(a, Tr.t("Texture Mods and HD Textures"), Look.TEXT2, Look.BORDER,
                v -> run(() -> a.openSettings(SettingsMenu.TEXTURES))));
        actions.addView(Look.hint(a, Tr.t("Kept in ") + AppFiles.HOME + Tr.t("/Mods. Mods are made for the Japanese "
                + "game; with the translation patch on, the mod's parts win over the patch's.")), Ui.matchWidth(dp(8)));
        Look.restoreFocus(list, focus);
    }

    private void action(View button) {
        actions.addView(button, Ui.matchWidth(dp(8)));
    }

    /** A button's work, unless a mod is already being installed or removed. */
    private void run(Runnable work) {
        if (!busy) work.run();
    }

    // --- installed mods ---------------------------------------------------------------------------

    /** One mod: its tick, name and version, author, what keeps it from working, ▲▼ and i. */
    private View modRow(List<Mods.Entry> entries, int index, List<String> warnings) {
        final Mods.Entry entry = entries.get(index);
        final ModPackage.Manifest mf = entry.mod.manifest;
        final LinearLayout card = new LinearLayout(a);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(dp(14), dp(10), dp(8), dp(10));
        card.setMinimumHeight(dp(Look.TOUCH));
        card.setBackground(Look.touch(a, entry.on ? Look.PANEL_HI : Look.PANEL, entry.on ? Look.GOLD : Look.BORDER));
        card.addView(Look.tick(a, entry.on));
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout titleLine = new LinearLayout(a);
        titleLine.setGravity(Gravity.CENTER_VERTICAL);
        final TextView title = Look.bold(a, mf.name, 15, Look.WASHI);
        title.setSingleLine(true);
        title.setEllipsize(android.text.TextUtils.TruncateAt.END);
        titleLine.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (!mf.version.isEmpty()) titleLine.addView(Look.text(a, "v" + mf.version, 12, Look.MUTED));
        words.addView(titleLine);
        if (!mf.author.isEmpty()) words.addView(Look.text(a, Tr.t("by ") + mf.author, 12, Look.TEXT2));
        final boolean hasWarnings = warnings != null && !warnings.isEmpty();
        final String state = !entry.on ? Tr.t("Off") : hasWarnings ? String.join(" ", warnings) : Tr.t("On");
        final TextView line = Look.bold(a, state, 12, !entry.on ? Look.MUTED : hasWarnings ? Look.GOLD_LIGHT : Look.OK);
        line.setPadding(0, dp(3), 0, 0);
        words.addView(line);
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        card.addView(words, wordsParams);
        final TextView about = Look.small(a, "i", Look.TEXT2, Look.BORDER, v -> details(entry, warnings));
        about.setMinWidth(dp(44));
        about.setContentDescription(Tr.t("Details"));
        card.addView(about);
        for (int dir = -1; dir <= 1; dir += 2) {
            final int to = index + dir;
            final boolean can = to >= 0 && to < entries.size();
            final TextView arrow = Look.small(a, dir < 0 ? "▲" : "▼", Look.TEXT2, Look.BORDER, can ? v -> {
                if (busy) return;
                Collections.swap(entries, index, to);
                Mods.save(a.settings, entries);
                afterChange();
            } : null);
            arrow.setMinWidth(dp(44));
            arrow.setContentDescription(dir < 0 ? Tr.t("Move up") : Tr.t("Move down"));
            if (!can) {
                arrow.setAlpha(0.4f);
                arrow.setFocusable(false);
            }
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            params.leftMargin = dp(4);
            card.addView(arrow, params);
        }
        card.setContentDescription(mf.name + ". " + state);
        return Look.focusable(card, v -> {
            if (busy) return;
            entry.on = !entry.on;
            Mods.save(a.settings, entries);
            afterChange();
        });
    }

    /** A change to the list: a game waiting in the background ends (it plays the old list), the page redraws. */
    private void afterChange() {
        a.endGame();
        show();
    }

    /** One mod's details, with Remove. */
    private void details(Mods.Entry entry, List<String> warnings) {
        showDetails(a, entry.mod, warnings, () -> {
            busy = true;
            a.endGame();
            new Thread(() -> {
                Mods.remove(a.settings, entry.mod.id);
                main.post(() -> {
                    busy = false;
                    reload();
                    Toast.makeText(a, entry.mod.name() + Tr.t(" is removed."), Toast.LENGTH_SHORT).show();
                });
            }, "mod-remove").start();
        });
    }

    /** The details sheet, shared with the game's menu: `remove` runs after the player confirms (null: no Remove). */
    static void showDetails(android.app.Activity activity, Mods.Installed mod, List<String> warnings, Runnable remove) {
        final ModPackage.Manifest mf = mod.manifest;
        final Sheet sheet = new Sheet(activity, mf.name + (mf.version.isEmpty() ? "" : " v" + mf.version),
                mf.author.isEmpty() ? null : Tr.t("by ") + mf.author);
        final Bitmap preview = preview(mod.preview(), Ui.dp(activity, 480));
        if (preview != null) {
            final ImageView image = new ImageView(activity);
            image.setImageBitmap(preview);
            image.setAdjustViewBounds(true);
            image.setScaleType(ImageView.ScaleType.FIT_CENTER);
            sheet.view(image);
        }
        if (!mf.description.isEmpty()) sheet.paragraph(mf.description);
        if (warnings != null) for (String w : warnings) sheet.warning(w, null);
        final List<String> files = Mods.describeFiles(mf);
        sheet.paragraph(files.isEmpty() ? Tr.t("Changes no game file (textures only).")
                : Tr.t("Changes:") + "\n• " + String.join("\n• ", files));
        if (mod.textures() != null) sheet.paragraph(Tr.t("Has its own textures, played while the mod is on."));
        if (!mf.requires.isEmpty()) sheet.note(Tr.t("Needs: ") + String.join(", ", mf.requires));
        if (!mf.conflicts.isEmpty()) sheet.note(Tr.t("Not together with: ") + String.join(", ", mf.conflicts));
        if (!mf.appMin.isEmpty()) sheet.note(String.format(Tr.t("For app version %s and newer."), mf.appMin));
        if (!mf.license.isEmpty()) sheet.note(Tr.t("License: ") + mf.license);
        sheet.note(mf.id + " · " + String.format(Locale.ROOT, "%.1f MB", mod.size / 1e6));
        // In the game's menu (remove null) a mod is not removed: the game reads its files while it runs.
        if (remove != null) {
            sheet.action(Tr.t("Remove"), null, false, true, () -> new Sheet(activity, Tr.t("Remove ") + mf.name + "?",
                    Tr.t("Its files are deleted from ") + AppFiles.HOME + Tr.t("/Mods. You can install it again later."))
                    .action(Tr.t("Remove"), null, true, true, remove)
                    .action(Tr.t("Cancel"), null, false, false, null)
                    .show());
        }
        sheet.action(Tr.t("Close"), null, true, false, null).show();
    }

    private static Bitmap preview(File file, int maxWidth) {
        if (!file.isFile()) return null;
        try {
            final BitmapFactory.Options bounds = new BitmapFactory.Options();
            bounds.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(file.getPath(), bounds);
            int sample = 1;
            while (bounds.outWidth / (sample * 2) >= maxWidth) sample *= 2;
            final BitmapFactory.Options options = new BitmapFactory.Options();
            options.inSampleSize = sample;
            return BitmapFactory.decodeFile(file.getPath(), options);
        } catch (RuntimeException | OutOfMemoryError e) {
            return null;
        }
    }

    // --- mods to install --------------------------------------------------------------------------

    /** The packages on the phone that are new, or newer than what is installed. */
    private void showAvailable(Mods.Plan plan) {
        final Map<String, Mods.Installed> installed = new LinkedHashMap<>();
        for (Mods.Entry e : plan.entries) installed.put(e.mod.id, e.mod);
        final List<View> found = new ArrayList<>();
        final Map<String, String> offered = new LinkedHashMap<>();  // id -> version offered
        for (Map.Entry<File, ModPackage.Manifest> e : local.entrySet()) {
            final ModPackage.Manifest mf = e.getValue();
            final Mods.Installed have = installed.get(mf.id);
            if (have != null && ModPackage.compareVersions(mf.version, have.version()) <= 0) continue;
            final String known = offered.get(mf.id);
            if (known != null && ModPackage.compareVersions(mf.version, known) <= 0) continue;
            offered.put(mf.id, mf.version);
            final File file = e.getKey();
            found.add(availableRow(mf, (have != null ? Tr.t("Update · ") : "") + Tr.t("On this phone: ") + file.getName(),
                    () -> confirmFile(file, mf)));
        }
        if (found.isEmpty()) return;
        available.addView(Look.label(a, Tr.t("Available")), Ui.matchWidth(dp(16)));
        for (View v : found) available.addView(v, Ui.matchWidth(dp(8)));
    }

    private View availableRow(ModPackage.Manifest mf, String state, Runnable install) {
        final LinearLayout card = new LinearLayout(a);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(14), dp(12), dp(14), dp(12));
        card.setMinimumHeight(dp(Look.TOUCH));
        card.setBackground(Look.touch(a, Look.PANEL, Look.BORDER));
        final LinearLayout titleLine = new LinearLayout(a);
        titleLine.setGravity(Gravity.CENTER_VERTICAL);
        titleLine.addView(Look.bold(a, mf.name, 15, Look.WASHI),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (!mf.version.isEmpty()) titleLine.addView(Look.text(a, "v" + mf.version, 12, Look.MUTED));
        card.addView(titleLine);
        if (!mf.author.isEmpty()) card.addView(Look.text(a, Tr.t("by ") + mf.author, 12, Look.TEXT2));
        if (!mf.description.isEmpty()) {
            final TextView about = Look.text(a, mf.description, 12, Look.MUTED);
            about.setPadding(0, dp(3), 0, 0);
            card.addView(about);
        }
        final TextView line = Look.bold(a, state, 12, Look.GOLD_LIGHT);
        line.setPadding(0, dp(4), 0, 0);
        card.addView(line);
        card.setContentDescription(mf.name + ". " + state);
        return Look.focusable(card, v -> run(install));
    }

    /** A .b2hmod from anywhere on the phone. */
    private void chooseFile() {
        FileBrowser.showFiles(a, FileBrowser.downloads(), Tr.t("Choose a .b2hmod file"), null,
                file -> file.getName().toLowerCase(Locale.ROOT).endsWith(Mods.EXTENSION),
                Tr.t("No folders or .b2hmod files here."), file -> new Thread(() -> {
                    try {
                        final ModPackage.Manifest mf = Mods.read(file);
                        main.post(() -> confirmFile(file, mf));
                    } catch (IOException e) {
                        main.post(() -> new Sheet(a, Tr.t("Can't use this file"), e.getMessage())
                                .action(Tr.t("OK"), null, true, false, null).show());
                    }
                }, "mod-read").start());
    }

    private void confirmFile(File file, ModPackage.Manifest mf) {
        final Mods.Installed have = Mods.installed(mf.id);
        final StringBuilder about = new StringBuilder();
        if (!mf.author.isEmpty()) about.append(Tr.t("by ")).append(mf.author);
        if (!mf.description.isEmpty()) about.append(about.length() > 0 ? "\n\n" : "").append(mf.description);
        final Sheet sheet = new Sheet(a, mf.name + (mf.version.isEmpty() ? "" : " v" + mf.version),
                about.length() > 0 ? about.toString() : null);
        if (have != null) {
            final int cmp = ModPackage.compareVersions(mf.version, have.version());
            sheet.note(cmp > 0 ? String.format(Tr.t("Updates the installed v%s."), have.version())
                    : String.format(Tr.t("Replaces the installed v%s."), have.version()));
        }
        if (!mf.appMin.isEmpty() && ModPackage.compareVersions(BuildConfig.VERSION_NAME, mf.appMin) < 0) {
            sheet.warning(String.format(Tr.t("Needs app version %s or newer."), mf.appMin),
                    Tr.t("It installs, but stays off until the app is updated."));
        }
        sheet.action(Tr.t("Install"), null, true, false, () -> install(file))
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /** Installs `file` with progress; the mod goes on top, ticked. */
    private void install(File file) {
        a.endGame();
        final ProgressBar bar = progressBar(a);
        final TextView label = Look.text(a, Tr.t("Checking the mod…"), 14, Look.TEXT2);
        final LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        box.addView(bar, Ui.matchWidth(dp(4)));
        box.addView(label, Ui.matchWidth(dp(6)));
        final Sheet sheet = new Sheet(a, Tr.t("Installing ") + file.getName(), Tr.t("Keep the app open until it is done."))
                .view(box).cancelable(false);
        sheet.show();
        busy = true;
        a.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new Thread(() -> {
            String failure = null;
            Mods.Installed done = null;
            try {
                done = Mods.install(file);
                Mods.addOnTop(a.settings, done.id);
            } catch (IOException e) {
                failure = e.getMessage() != null ? e.getMessage() : e.toString();
            } catch (RuntimeException | Error e) {
                failure = e.toString();
            }
            final String error = failure;
            final Mods.Installed installed = done;
            main.post(() -> {
                busy = false;
                a.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                sheet.dismiss();
                reload();
                if (error != null) {
                    new Sheet(a, Tr.t("The mod couldn't be installed"), error).action(Tr.t("OK"), null, true, false, null).show();
                } else if (installed != null) {
                    Toast.makeText(a, installed.name() + Tr.t(" is installed and on."), Toast.LENGTH_LONG).show();
                }
            });
        }, "mod-install").start();
    }

    // --- before the game ----------------------------------------------------------------------------

    /**
     * Builds the ticked mods' layer when it isn't made yet (the first start after a change), with progress, then
     * runs `then`. A failure starts the game without mods and says why; Start Without Mods skips it this once.
     */
    static void prepare(LauncherActivity activity, AppSettings settings, Runnable then) {
        final boolean needed;
        try {
            needed = AppFiles.hasFileAccess(activity) && Mods.needsBuild(activity, settings);
        } catch (RuntimeException e) {
            android.util.Log.e("Basara", "could not read the mods", e);
            then.run();
            return;
        }
        if (!needed) {
            then.run();
            return;
        }
        final Handler main = new Handler(Looper.getMainLooper());
        final ProgressBar bar = progressBar(activity);
        final TextView label = Look.text(activity, Tr.t("Checking your game file…"), 14, Look.TEXT2);
        final LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.addView(bar, Ui.matchWidth(Ui.dp(activity, 4)));
        box.addView(label, Ui.matchWidth(Ui.dp(activity, 6)));
        final AtomicBoolean cancel = new AtomicBoolean();
        final Sheet sheet = new Sheet(activity, Tr.t("Preparing mods"), Tr.t("Done once after the mods or the patch "
                + "change; the next starts are quick.")).view(box).cancelable(false);
        sheet.actionStay(Tr.t("Start Without Mods"), false, button -> {
            cancel.set(true);
            button.setText(Tr.t("Stopping…"));
        });
        sheet.show();
        activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new Thread(() -> {
            ModLayer.Result result = null;
            String failure = null;
            try {
                result = Mods.build(activity, settings, (done, total, path) -> main.post(() -> {
                    if (cancel.get()) return;
                    bar.setIndeterminate(false);
                    bar.setProgress(done * 1000 / Math.max(1, total));
                    label.setText(String.format(Locale.ROOT, Tr.t("Preparing… %d of %d files"), done, total));
                }), cancel);
            } catch (IOException e) {
                failure = e.getMessage() != null ? e.getMessage() : e.toString();
                android.util.Log.e("Basara", "could not prepare the mods", e);
            } catch (RuntimeException | OutOfMemoryError e) {
                failure = e.toString();
                android.util.Log.e("Basara", "could not prepare the mods", e);
            }
            if (failure != null || cancel.get()) Mods.skipOnce(activity, settings);
            final String error = failure;
            final ModLayer.Result made = result;
            main.post(() -> {
                activity.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                sheet.dismiss();
                if (error != null) {
                    new Sheet(activity, Tr.t("Mods are off for this start"), error)
                            .action(Tr.t("Play"), null, true, false, then)
                            .onCancel(then)
                            .show();
                    return;
                }
                if (made != null && !made.refused.isEmpty()) {
                    Toast.makeText(activity, String.format(Locale.ROOT, Tr.t("%d mods are off: see why on the Mods page."),
                            made.refused.size()), Toast.LENGTH_LONG).show();
                }
                then.run();
            });
        }, "mods-prepare").start();
    }

    // --- views ------------------------------------------------------------------------------------

    static ProgressBar progressBar(android.app.Activity activity) {
        final ProgressBar bar = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        bar.setProgressTintList(ColorStateList.valueOf(Look.GOLD));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(Look.BORDER));
        bar.setIndeterminateTintList(ColorStateList.valueOf(Look.GOLD));
        bar.setMax(1000);
        bar.setIndeterminate(true);
        return bar;
    }

    private int dp(int value) { return Ui.dp(a, value); }
}
