package com.shiinobu.basara;

import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.ParcelFileDescriptor;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/**
 * A new install's four pages before the start screen (FirstRunFile and FirstRunDevice in the mockups):
 * 1 file access (the log, save backups and mods live on the phone's storage; required, as the old start
 * was), 2 the game file and how to load it, 3 the settings picked for this phone (DeviceProfile's
 * preset, which can be changed here), 4 Ready. Shown until done; the game file page can be left for later,
 * as the old start's file picker could be cancelled.
 */
final class FirstRunPages {
    private final LauncherActivity a;

    // The game file page: what is picked, how it loads, what Download holds.
    private static final int KEEP = 0, STORAGE = 1, SYSTEM = 2, FOUND = 3;
    private int pick = -1;
    private boolean extract = true;
    private boolean extractChosen;
    private final List<Found> found = new ArrayList<>();
    private boolean scanning, scanned;

    // The phone page: the preset level chosen (DeviceProfile.lowEndValues; 0 is no preset).
    private int level = -1;

    /** An ISO or RVZ in Download, and whether it is this game. */
    private static final class Found {
        final File file;
        String problem;  // null: RBSJ08
        boolean read;

        Found(File file) {
            this.file = file;
        }
    }

    FirstRunPages(LauncherActivity activity) {
        a = activity;
    }

    /** Extract (true) or Read from File, as chosen on the game file page. */
    boolean extract() {
        return extract;
    }

    /** Whether a game file was loading, and whether one was ready, when the file page was drawn. */
    private boolean drawnImporting, drawnReady;

    /** A game file started or stopped loading: the file page's button follows. */
    void refresh() {
        if (a.importing != drawnImporting && a.showingFirstRun(2)) a.showFirstRun(2);
    }

    View page(int step) {
        switch (step) {
            case 1: return accessPage();
            case 2: return filePage();
            case 3: return phonePage();
            default: return readyPage();
        }
    }

    // --- 1: file access --------------------------------------------------------------------------

    private View accessPage() {
        final LinearLayout page = column();
        page.addView(Look.steps(a, 1, 4, "準備"));
        page.addView(intro(Tr.t("Before you start"), Tr.t("The game keeps its log, save backups and texture mods in the ")
                + AppFiles.HOME + Tr.t(" folder on your phone's storage, so a problem can be reported. It needs file "
                + "access for that.")), gap(20));

        page.addView(Look.label(a, Tr.t("Language")), gap(20));
        final Ui.FlowLayout languages = new Ui.FlowLayout(a, dp(6));
        final String[] names = {Tr.t("Auto"), "English", "Bahasa Indonesia"};
        for (int i = 0; i < names.length; ++i) {
            final int which = i;
            languages.addView(Look.segment(a, names[i], a.settings.language() == i, true, v -> {
                if (which == a.settings.language()) return;
                a.settings.setLanguage(which);
                Tr.init(a);
                a.showFirstRun(1);  // drawn again in the new language
            }));
        }
        page.addView(languages, gap(6));

        final boolean allowed = AppFiles.hasFileAccess(a);
        if (allowed) {
            page.addView(stateCard(Look.Glyph.CHECK, Look.OK, Tr.t("File access allowed"),
                    Tr.t("Logs, save backups and mods can be written.")), gap(20));
        } else {
            page.addView(Look.label(a, Tr.t("How")), gap(20));
            page.addView(numbered("1", Tr.t("Open Settings"), AppFiles.fileAccessStep()), gap(6));
            page.addView(numbered("2", Tr.t("Come back"), Tr.t("This page carries on by itself.")), gap(8));
        }
        page.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final TextView next = Look.primary(a, (allowed ? Tr.t("Next") : Tr.t("Allow File Access"))
                .toUpperCase(Locale.getDefault()), v -> {
                    if (AppFiles.hasFileAccess(a)) a.showFirstRun(2);
                    else a.openFileAccessSettings();
                });
        page.addView(next, gap(24));
        return scroll(page);
    }

    // --- 2: the game file ------------------------------------------------------------------------

    private View filePage() {
        final boolean ready = AppFiles.gameReady(a);
        if (!scanned && !scanning) scan();
        // A game file that just came in is what Next keeps (Back from the phone page lands here).
        if (pick < 0 || (ready && !drawnReady)) pick = ready ? KEEP : firstMatch() >= 0 ? FOUND + firstMatch() : STORAGE;
        drawnReady = ready;
        final long free = AppFiles.dataDir(a).getUsableSpace();
        final boolean room = free > (4600L << 20);
        if (!extractChosen) extract = room;

        drawnImporting = a.importing;
        final LinearLayout page = column();
        page.addView(Look.steps(a, 2, 4, "選択"));
        page.addView(intro(Tr.t("Choose your game file"), Tr.t("Use your own ISO or RVZ of Sengoku BASARA 2 Heroes, "
                + "Japanese version (RBSJ08).")), gap(20));

        if (ready) {
            final boolean unpacked = AppFiles.gameSource(a) == null;
            page.addView(option(Tr.t("Keep the game file you have"), "RBSJ08 · " + (unpacked ? Tr.t("unpacked")
                    : Tr.t("read from the file")), pick == KEEP, null, () -> pickThis(KEEP)), gap(20));
        }

        page.addView(Look.label(a, Tr.t("Where to look?")), gap(20));
        page.addView(option(Tr.t("Search the phone's storage"), Tr.t("The app's own file browser, opening on Download. "
                + "It uses the file access you gave."), pick == STORAGE, null, () -> pickThis(STORAGE)), gap(6));
        page.addView(option(Tr.t("Use the system picker"), Tr.t("The phone's own picker: Download, an SD card or Drive."),
                pick == SYSTEM, null, () -> pickThis(SYSTEM)), gap(8));

        if (scanning || !found.isEmpty()) {
            page.addView(Look.label(a, Tr.t("Found in Download")), gap(20));
            if (scanning && found.isEmpty()) {
                page.addView(Look.text(a, Tr.t("Looking in Download…"), 13, Look.MUTED), gap(6));
            }
            for (int i = 0; i < found.size(); ++i) {
                page.addView(foundCard(i), gap(i == 0 ? 6 : 8));
            }
        }

        page.addView(Look.label(a, Tr.t("How to load")), gap(20));
        final LinearLayout ways = new LinearLayout(a);
        final LinearLayout unpack = way(Tr.t("Extract"), true, room
                ? Tr.t("Once, about 4 GB. The fastest loading.")
                : String.format(Locale.ROOT, Tr.t("Needs about 4 GB free; this phone has %.1f GB."), free / 1073741824.0),
                extract, () -> {
                    extract = true;
                    extractChosen = true;
                    a.showFirstRun(2);
                });
        ways.addView(unpack, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        final LinearLayout read = way(Tr.t("Read directly"), false, Tr.t("Saves space; loads a bit slower. The file "
                + "must stay where it is."), !extract, () -> {
                    extract = false;
                    extractChosen = true;
                    a.showFirstRun(2);
                });
        final LinearLayout.LayoutParams readParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
        readParams.leftMargin = dp(10);
        ways.addView(read, readParams);
        page.addView(ways, gap(6));

        page.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final TextView next = Look.primary(a, Tr.t("Next").toUpperCase(Locale.getDefault()), v -> onFileNext());
        if (a.importing) {
            next.setEnabled(false);
            next.setAlpha(0.6f);
            next.setText(Tr.t("Loading your game…"));
        }
        page.addView(buttons(true, next), gap(24));
        if (!ready) {
            final TextView later = Look.link(a, Tr.t("Choose it later"), v -> a.finishFirstRun(false));
            final LinearLayout.LayoutParams laterParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            laterParams.gravity = Gravity.CENTER_HORIZONTAL;
            laterParams.topMargin = dp(4);
            page.addView(later, laterParams);
        }
        return scroll(page);
    }

    private void pickThis(int which) {
        pick = which;
        a.showFirstRun(2);
    }

    private int firstMatch() {
        for (int i = 0; i < found.size(); ++i) {
            if (found.get(i).read && found.get(i).problem == null) return i;
        }
        return -1;
    }

    private void onFileNext() {
        if (a.importing) return;
        if (pick == KEEP && AppFiles.gameReady(a)) {
            a.showFirstRun(3);
        } else if (pick >= FOUND && pick - FOUND < found.size()) {
            a.loadGame(Uri.fromFile(found.get(pick - FOUND).file), extract);
        } else if (pick == SYSTEM) {
            a.pickWithSystem();
        } else {
            a.browseForFirstRun();
        }
    }

    /** The newest ISO and RVZ files in Download (up to three), each checked for the game's ID off the UI thread. */
    private void scan() {
        if (!AppFiles.hasFileAccess(a)) {
            scanned = true;
            return;
        }
        scanning = true;
        new Thread(() -> {
            final List<Found> list = new ArrayList<>();
            final File[] files = FileBrowser.downloads().listFiles(f -> f.isFile() && FileBrowser.isGameFile(f));
            if (files != null) {
                Arrays.sort(files, (x, y) -> Long.compare(y.lastModified(), x.lastModified()));
                for (int i = 0; i < files.length && i < 3; ++i) {
                    final Found f = new Found(files[i]);
                    try (ParcelFileDescriptor fd = ParcelFileDescriptor.open(files[i], ParcelFileDescriptor.MODE_READ_ONLY)) {
                        f.problem = AppFiles.headerProblem(DiscImport.readHeader(fd.getFd()));
                    } catch (Exception e) {
                        f.problem = Tr.t("It can't be read as a disc.");
                    }
                    f.read = true;
                    list.add(f);
                }
            }
            a.runOnUiThread(() -> {
                scanning = false;
                scanned = true;
                found.clear();
                found.addAll(list);
                // The first match is picked when nothing else was chosen yet.
                if (!AppFiles.gameReady(a) && pick == STORAGE && firstMatch() >= 0) pick = FOUND + firstMatch();
                if (!a.isFinishing() && a.showingFirstRun(2)) a.showFirstRun(2);
            });
        }, "find-game-file").start();
    }

    private View foundCard(int index) {
        final Found f = found.get(index);
        final boolean match = f.read && f.problem == null;
        final boolean chosen = pick == FOUND + index;
        final LinearLayout card = new LinearLayout(a);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(dp(14), dp(12), dp(14), dp(12));
        card.setMinimumHeight(dp(Look.TOUCH));
        card.setBackground(Look.touch(a, chosen ? Look.PANEL_HI : Look.PANEL, chosen ? Look.GOLD : Look.BORDER));
        card.addView(new Look.Glyph(a, Look.Glyph.DISC, Look.GOLD, 1.75f), new LinearLayout.LayoutParams(dp(22), dp(22)));
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        final TextView name = Look.bold(a, f.file.getName(), 14, Look.WASHI);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        words.addView(name);
        words.addView(Look.text(a, !f.read ? Tr.t("Checking…") : match ? Tr.t("Matches: RBSJ08") : f.problem, 12,
                !f.read ? Look.MUTED : match ? Look.OK : Look.ERROR));
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        card.addView(words, wordsParams);
        if (!match) {
            card.setAlpha(0.7f);
            return card;  // not this game: shown so the player knows why it is not picked
        }
        return Look.focusable(card, v -> pickThis(FOUND + index));
    }

    /** One way to load, as a card beside the other; Extract carries the recommended seal (推). */
    private LinearLayout way(String name, boolean recommended, String about, boolean chosen, Runnable onPick) {
        final LinearLayout card = new LinearLayout(a);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(12), dp(12), dp(12), dp(12));
        card.setMinimumHeight(dp(Look.TOUCH));
        card.setBackground(Look.touch(a, chosen ? Look.PANEL_HI : Look.PANEL, chosen ? Look.GOLD : Look.BORDER));
        final LinearLayout line = new LinearLayout(a);
        line.setGravity(Gravity.CENTER_VERTICAL);
        line.addView(Look.bold(a, name, 15, Look.WASHI));
        if (recommended) {
            final TextView seal = Look.seal(a, "推", 18, 11, Look.WASHI);
            final LinearLayout.LayoutParams sealParams = (LinearLayout.LayoutParams) seal.getLayoutParams();
            sealParams.leftMargin = dp(6);
            line.addView(seal, sealParams);
        }
        card.addView(line);
        final TextView text = Look.text(a, about, 12, Look.MUTED);
        text.setPadding(0, dp(4), 0, 0);
        card.addView(text);
        card.setContentDescription(name + ". " + about);
        return Look.focusable(card, v -> onPick.run());
    }

    // --- 3: the phone ----------------------------------------------------------------------------

    private View phonePage() {
        final AppSettings settings = a.settings;
        final String gpu = settings.gpuName();
        if (level < 0) level = settings.lowEndLevel();
        final int recommended = DeviceProfile.lowEnd(a, settings) ? 1 : 0;

        final LinearLayout page = column();
        page.addView(Look.steps(a, 3, 4, "調整"));
        page.addView(intro(Tr.t("Tuned for your phone"), Tr.t("Your phone was checked and the settings that suit it "
                + "best were picked. You can change them any time.")), gap(20));

        final LinearLayout phone = Look.card(a, false);
        phone.addView(new Look.Glyph(a, Look.Glyph.PHONE, Look.GOLD, 1.75f), new LinearLayout.LayoutParams(dp(24), dp(24)));
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(Look.bold(a, phoneName(), 15, Look.WASHI));
        final StringBuilder chip = new StringBuilder();
        if (Build.VERSION.SDK_INT >= 31 && !Build.SOC_MODEL.isEmpty() && !Build.SOC_MODEL.equals(Build.UNKNOWN)) {
            chip.append(Build.SOC_MODEL).append(" · ");
        }
        chip.append(gpu.isEmpty() ? "GPU ?" : gpu);
        final long ram = DeviceProfile.ramMb(a);
        if (ram > 0) chip.append(" · RAM ").append(Math.round(ram / 1024.0)).append(" GB");
        words.addView(Look.text(a, chip.toString(), 12, Look.MUTED));
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        phone.addView(words, wordsParams);
        page.addView(phone, gap(20));

        page.addView(Look.label(a, Tr.t("Performance preset")), gap(20));
        final java.util.Map<String, Object> ultra = DeviceProfile.lowEndValues(gpu, 2);
        final java.util.Map<String, Object> low = DeviceProfile.lowEndValues(gpu, 1);
        page.addView(preset(2, Tr.t("Ultra Low"), render((Float) ultra.get("resolution_scale")) + " · "
                + display(360) + " · " + Tr.t("30 FPS lock"), recommended), gap(6));
        page.addView(preset(1, Tr.t("Low-End"), render((Float) low.get("resolution_scale")) + " · " + display(480)
                + " · " + Tr.t("frame skip"), recommended), gap(8));
        // No preset: what the device profile picked (the values from before a preset, while one is on).
        final float scale = ((Number) settings.beforeLowEnd("resolution_scale", 1f)).floatValue();
        final boolean fsrOn = (Boolean) settings.beforeLowEnd("fsr_on", true);
        final boolean skip = (Boolean) settings.beforeLowEnd("frameskip", false);
        final int upscaler = fsrOn ? settings.upscaler() + 1 : 0;
        page.addView(preset(0, Tr.t("Standard"), render(scale) + " · "
                + (upscaler == 0 ? Tr.t("no upscaler") : Tr.t(SettingsMenu.UPSCALERS[upscaler]))
                + (skip ? " · " + Tr.t("frame skip") : ""), recommended), gap(8));

        page.addView(Look.hint(a, Tr.t("Touch controls, gamepad and graphics can be changed later in Settings.")), gap(20));
        page.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final TextView next = Look.primary(a, Tr.t("Next").toUpperCase(Locale.getDefault()), v -> {
            applyPreset();
            a.showFirstRun(4);
        });
        page.addView(buttons(true, next), gap(24));
        return scroll(page);
    }

    private View preset(int which, String name, String about, int recommended) {
        View badge = null;
        if (which == recommended) {
            final LinearLayout tag = new LinearLayout(a);
            tag.setGravity(Gravity.CENTER_VERTICAL);
            tag.setBackgroundColor(Look.CRIMSON);
            tag.setPadding(dp(6), dp(1), dp(6), dp(1));
            tag.addView(Look.kanji(a, "推", 11, Look.WASHI, false));
            final TextView words = Look.bold(a, Tr.t("Recommended"), 11, Look.WASHI);
            words.setPadding(dp(4), 0, 0, 0);
            tag.addView(words);
            badge = tag;
        }
        return option(name, about, level == which, badge, () -> {
            level = which;
            a.showFirstRun(3);
        });
    }

    /** The preset chosen on the phone page, put in place (the same as Settings > Performance > Preset). */
    private void applyPreset() {
        final AppSettings settings = a.settings;
        if (level < 0 || level == settings.lowEndLevel()) return;
        settings.undoLowEnd();  // a switch between levels keeps the backup from before either
        if (level > 0) settings.applyLowEnd(DeviceProfile.lowEndValues(settings.gpuName(), level), level);
        try {
            AppFiles.writeConfig(a, settings);
        } catch (Exception e) {
            android.util.Log.e("Basara", "could not save the settings", e);
        }
    }

    private static String render(float scale) {
        final String factor = scale == Math.rint(scale) ? String.valueOf((int) scale) : String.valueOf(scale);
        return String.format(Locale.ROOT, Tr.t("Render %s"), factor + "×");
    }

    private static String display(int lines) {
        return String.format(Locale.ROOT, Tr.t("display %dp"), lines);
    }

    private static String phoneName() {
        final String maker = Build.MANUFACTURER == null ? "" : Build.MANUFACTURER;
        final String model = Build.MODEL == null ? "" : Build.MODEL;
        if (model.toLowerCase(Locale.ROOT).startsWith(maker.toLowerCase(Locale.ROOT))) return model;
        return (maker.isEmpty() ? "" : Character.toUpperCase(maker.charAt(0)) + maker.substring(1) + " ") + model;
    }

    // --- 4: ready --------------------------------------------------------------------------------

    private View readyPage() {
        final AppSettings settings = a.settings;
        final LinearLayout page = column();
        page.addView(Look.steps(a, 4, 4, "出陣"));
        page.addView(intro(Tr.t("Ready for battle"), Tr.t("Everything is set. Start the game now, or look around the "
                + "start screen first.")), gap(20));

        final LinearLayout summary = Look.card(a, true);
        final boolean ready = AppFiles.gameReady(a);
        summary.addView(summaryLine(ready, Tr.t("Game file"), ready
                ? "RBSJ08 · " + (AppFiles.gameSource(a) == null ? Tr.t("unpacked") : Tr.t("read from the file"))
                : Tr.t("Not chosen yet")));
        final int preset = settings.lowEndLevel();
        summary.addView(summaryLine(true, Tr.t("Preset"), preset == 2 ? Tr.t("Ultra Low") : preset == 1
                ? Tr.t("Low-End") : Tr.t("Standard")), gap(10));
        final GpuDrivers.Driver driver = GpuDrivers.find(a, settings.gpuDriver());
        summary.addView(summaryLine(true, Tr.t("GPU Driver"), driver != null ? driver.label() : Tr.t("System")), gap(10));
        page.addView(summary, gap(20));
        page.addView(Look.hint(a, Tr.t("In the game, the phone's Back opens the menu with every setting.")), gap(16));

        page.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final LinearLayout start = new LinearLayout(a);
        start.setGravity(Gravity.CENTER);
        start.setMinimumHeight(dp(52));
        start.setBackground(Look.touch(a, Look.CRIMSON, Look.GOLD));
        start.addView(Look.kanji(a, "出陣", 22, Look.GOLD_LIGHT, true));
        final TextView label = Look.bold(a, Tr.t("Start Game").toUpperCase(Locale.getDefault()), 15, Look.WASHI);
        label.setLetterSpacing(0.06f);
        label.setPadding(dp(10), 0, 0, 0);
        start.addView(label);
        start.setContentDescription(Tr.t("Start Game"));
        Look.focusable(start, v -> a.finishFirstRun(true));
        page.addView(buttons(true, start), gap(24));
        final TextView home = Look.link(a, Tr.t("Go to the start screen"), v -> a.finishFirstRun(false));
        final LinearLayout.LayoutParams homeParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        homeParams.gravity = Gravity.CENTER_HORIZONTAL;
        homeParams.topMargin = dp(4);
        page.addView(home, homeParams);
        return scroll(page);
    }

    private View summaryLine(boolean ok, String name, String value) {
        final LinearLayout line = new LinearLayout(a);
        line.setGravity(Gravity.CENTER_VERTICAL);
        line.addView(new Look.Glyph(a, ok ? Look.Glyph.CHECK : Look.Glyph.ALERT, ok ? Look.OK : Look.GOLD, 2.25f),
                new LinearLayout.LayoutParams(dp(18), dp(18)));
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(Look.text(a, name, 12, Look.MUTED));
        words.addView(Look.bold(a, value, 14, Look.WASHI));
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        params.leftMargin = dp(12);
        line.addView(words, params);
        return line;
    }

    // --- pieces ----------------------------------------------------------------------------------

    private LinearLayout column() {
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(24), dp(24), dp(24), dp(24));
        return page;
    }

    /**
     * The page in a scroll view that fills the screen (the buttons at the bottom of a tall phone). A
     * gamepad's first press lands on the page's first control, as Android picks.
     */
    private View scroll(LinearLayout page) {
        final ScrollView scroll = new ScrollView(a);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(page);
        return scroll;
    }

    /** The page's title (heading font) and the line under it. */
    private View intro(String title, String about) {
        final LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        box.addView(Look.heading(a, title, 26));
        final TextView text = Look.text(a, about, 15, Look.TEXT2);
        text.setPadding(0, dp(8), 0, 0);
        box.addView(text);
        return box;
    }

    /** A choice card: the radio mark, the name (with `badge` beside it), a line under it. */
    private View option(String name, String about, boolean chosen, View badge, Runnable onPick) {
        final LinearLayout card = new LinearLayout(a);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(dp(14), dp(12), dp(14), dp(12));
        card.setMinimumHeight(dp(Look.TOUCH));
        card.setBackground(Look.touch(a, chosen ? Look.PANEL_HI : Look.PANEL, chosen ? Look.GOLD : Look.BORDER));
        card.addView(new Look.Radio(a, chosen), new LinearLayout.LayoutParams(dp(20), dp(20)));
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout line = new LinearLayout(a);
        line.setGravity(Gravity.CENTER_VERTICAL);
        line.addView(Look.bold(a, name, 15, Look.WASHI));
        if (badge != null) {
            final LinearLayout.LayoutParams badgeParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            badgeParams.leftMargin = dp(8);
            line.addView(badge, badgeParams);
        }
        words.addView(line);
        if (about != null) {
            final TextView text = Look.text(a, about, 12, chosen ? Look.TEXT2 : Look.MUTED);
            text.setPadding(0, dp(3), 0, 0);
            words.addView(text);
        }
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        card.addView(words, wordsParams);
        card.setContentDescription(name + (about != null ? ". " + about : ""));
        card.setSelected(chosen);
        return Look.focusable(card, v -> onPick.run());
    }

    /** A done state in a card: a coloured ring with its mark, a name and a line. */
    private View stateCard(String glyph, int color, String name, String about) {
        final LinearLayout card = Look.card(a, false);
        final FrameLayout ring = new FrameLayout(a);
        final android.graphics.drawable.GradientDrawable circle = new android.graphics.drawable.GradientDrawable();
        circle.setShape(android.graphics.drawable.GradientDrawable.OVAL);
        circle.setColor(Color.TRANSPARENT);
        circle.setStroke(Math.max(1, Look.dp(a, 1.5f)), color);
        ring.setBackground(circle);
        ring.addView(new Look.Glyph(a, glyph, color, 2.5f), new FrameLayout.LayoutParams(dp(16), dp(16), Gravity.CENTER));
        card.addView(ring, new LinearLayout.LayoutParams(dp(28), dp(28)));
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(Look.bold(a, name, 15, Look.WASHI));
        words.addView(Look.text(a, about, 12, Look.MUTED));
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        params.leftMargin = dp(12);
        card.addView(words, params);
        return card;
    }

    /** A step of what to do: its number in gold, the name, a line under it. */
    private View numbered(String number, String name, String about) {
        final LinearLayout row = new LinearLayout(a);
        row.setPadding(dp(14), dp(12), dp(14), dp(12));
        row.setBackground(Look.box(a, Look.PANEL, Look.BORDER));
        row.addView(Look.bold(a, number + ".", 15, Look.GOLD_LIGHT), new LinearLayout.LayoutParams(dp(24),
                ViewGroup.LayoutParams.WRAP_CONTENT));
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(Look.bold(a, name, 15, Look.WASHI));
        words.addView(Look.text(a, about, 12, Look.MUTED));
        row.addView(words, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return row;
    }

    /** Back (a third) and the page's main button (two thirds), as the mockups' footers. */
    private View buttons(boolean back, View next) {
        final LinearLayout row = new LinearLayout(a);
        if (back) {
            final TextView button = Look.outline(a, Tr.t("Back"), Look.TEXT2, Look.BORDER, v -> a.onBackPressed());
            button.setTypeface(Look.body(a));
            button.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 15);
            row.addView(button, new LinearLayout.LayoutParams(0, dp(52), 1f));
        }
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, dp(52), back ? 2f : 1f);
        if (back) params.leftMargin = dp(12);
        row.addView(next, params);
        return row;
    }

    private LinearLayout.LayoutParams gap(int topDp) {
        return Ui.matchWidth(dp(topDp));
    }

    private int dp(float value) {
        return Look.dp(a, value);
    }
}
