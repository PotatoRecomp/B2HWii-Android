package com.shiinobu.basara;

import android.app.Activity;
import android.graphics.Color;
import android.util.DisplayMetrics;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * The settings, one section at a time, drawn into a column the caller owns: the launcher's settings
 * page (under its category tabs) or the in-game menu. Each change is saved to the app's preferences and
 * written to Config.toml at once, then `onChanged` runs (the game applies what it can while playing).
 *
 * Settings that are only read when the game starts carry a RESTART tag: they are saved, and apply the
 * next time the game starts. Both draw the rows in the launcher's look (Look) with one builder (row):
 * each description shows its first sentence on one line, and a "?" (or a gamepad on the row) opens the
 * rest in place, so the pages stay short and calm (docs-ui/DESIGN.md).
 */
final class SettingsMenu {
    private static final String TAG = "Basara";

    static final int DISPLAY = 0, GRAPHICS = 1, PERFORMANCE = 2, CONTROLS = 3, SAVE_DATA = 4, CHEATS = 5,
            TEXTURES = 6, SYSTEM = 7, DEVELOPER = 8;
    /** The in-game pause screen's Quick Settings (Pause.dc.html): not a tab, so it has no name. */
    static final int QUICK = 9;
    /** The game's Save State category (experimental save states): only in the game's menu, while switched on. */
    static final int STATES = 10;
    private static final String[] NAMES = {"Display", "Graphics", "Performance", "Controls", "Save Data",
        "Cheats", "Textures", "System", "Developer"};
    private static final int[] ICONS = {R.drawable.ic_display, R.drawable.ic_graphics, R.drawable.ic_performance,
        R.drawable.ic_controls, R.drawable.ic_save, R.drawable.ic_cheats, R.drawable.ic_textures,
        R.drawable.ic_system, R.drawable.ic_developer};

    static String name(int section) { return section == STATES ? Tr.t("Save State") : Tr.t(NAMES[section]); }
    static int icon(int section) { return section == STATES ? R.drawable.ic_save : ICONS[section]; }
    /** Sections a player should know are risky (warning colour on their tab). */
    static boolean risky(int section) { return section == CHEATS || section == STATES; }
    /** A tab shown greyed out that cannot be opened: Cheats in a build without them (-PbasaraCheats). */
    static boolean disabled(int section) { return section == CHEATS && !BuildConfig.CHEATS; }

    /**
     * The game's menu holds every setting, System last; the tabs shrink their text to fit one row.
     * Cheats is listed in every build, greyed out without BuildConfig.CHEATS.
     */
    static int[] gameSections() {
        return gameSections(false);
    }

    /** As above, with Save State after Save Data while save states are on (GameActivity.saveStatesShown). */
    static int[] gameSections(boolean states) {
        return states ? new int[] {DISPLAY, GRAPHICS, PERFORMANCE, CONTROLS, SAVE_DATA, STATES, CHEATS, TEXTURES, SYSTEM}
                : new int[] {DISPLAY, GRAPHICS, PERFORMANCE, CONTROLS, SAVE_DATA, CHEATS, TEXTURES, SYSTEM};
    }

    /** The game's own rows for System (game file, updates). */
    interface SystemRows { void fill(SettingsMenu menu); }

    /** Puts a save backup in (null: undoes the last import); the owner ends a running game first. */
    interface SaveImport { void run(java.io.File file); }

    private final Activity activity;
    private final LinearLayout rows;
    private final boolean inGame;
    /** The launcher's portrait rows, every description in full (the game's landscape rows keep them short). */
    private final boolean described;
    private final Runnable onChanged;
    private AppSettings settings;
    private int section = DISPLAY;
    SystemRows systemRows;
    /** The game's Save State rows (GameActivity.stateRows); null outside the game. */
    SystemRows stateRows;
    /**
     * Closes the game's menu and lets the game run (a save state is made at the game's next frame; Save On-Screen
     * Textures and Reload Textures work on its next frames).
     */
    Runnable resumeGame;
    /** The game's menu lists its categories again (Save States switched on or off). */
    Runnable sectionsChanged;
    /** The owner draws its own frame (tabs, title, buttons) again in the new language. */
    Runnable languageChanged;
    /** The launcher: Graphics > GPU Driver opens its GPU Driver page instead of listing the drivers here. */
    Runnable openGpuDrivers;
    /** The launcher imports a save itself; the game hands it to the launcher (null). */
    SaveImport saveImport;
    /** The launcher: Textures > Install Mods opens its Mods page (the game has none: mods install there). */
    Runnable manageMods;

    SettingsMenu(Activity activity, LinearLayout rows, boolean inGame, Runnable onChanged) {
        this.activity = activity;
        this.rows = rows;
        this.inGame = inGame;
        this.described = !inGame;
        this.onChanged = onChanged;
        this.settings = new AppSettings(activity);
        // A gamepad on a row shows its whole description; the rows keep it to one line otherwise. Held only
        // while the rows are on screen: the launcher's window outlives many settings pages.
        final android.view.ViewTreeObserver.OnGlobalFocusChangeListener focus = (before, now) -> {
            describe(before, false);
            describe(now, true);
        };
        rows.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            @Override
            public void onViewAttachedToWindow(View v) {
                v.getViewTreeObserver().addOnGlobalFocusChangeListener(focus);
            }

            @Override
            public void onViewDetachedFromWindow(View v) {
                v.getViewTreeObserver().removeOnGlobalFocusChangeListener(focus);
            }
        });
    }

    /** A row's description: the first sentence on one line, all of it when opened ("?" or a gamepad on it). */
    private static final class Help {
        final String key, summary, full;
        final TextView line;
        Help(String key, String summary, String full, TextView line) {
            this.key = key;
            this.summary = summary;
            this.full = full;
            this.line = line;
        }
    }

    /** The rows whose "?" was opened, by name: kept while the rows are drawn again after each change. */
    private final java.util.Set<String> opened = new java.util.HashSet<>();

    /** Opens or shuts the description of the row holding `focus` (row() tags the row with it). */
    private void describe(View focus, boolean whole) {
        for (View at = focus; at != null && at.getParent() instanceof View; at = (View) at.getParent()) {
            if (at.getParent() != rows) continue;
            if (at.getTag() instanceof Help) showHelp((Help) at.getTag(), whole || opened.contains(((Help) at.getTag()).key));
            return;
        }
    }

    private static void showHelp(Help help, boolean whole) {
        help.line.setText(whole ? help.full : help.summary);
        help.line.setMaxLines(whole ? Integer.MAX_VALUE : 1);
        help.line.setTextColor(whole ? Look.TEXT2 : Look.MUTED);
    }

    int section() { return section; }

    private void save() {
        try {
            AppFiles.writeConfig(activity, settings);
        } catch (Exception e) {
            Log.e(TAG, "could not save the settings", e);
        }
    }

    /** After a change: save, tell the owner, and draw the section again with the new values. */
    void changed() {
        save();
        if (onChanged != null) onChanged.run();
        show(section);
    }

    /** Draws `index` again in place (the views swap before the next frame, so nothing jumps). */
    void show(int index) {
        if (index == TEXTURES && section != index && !hdBusy) hdCacheBytes = -1;  // count again on entry
        // A gamepad keeps its place in the category (the rows are made again after each change).
        final int[] focus = index == section ? Look.focusPath(rows) : null;
        section = index;
        settings = new AppSettings(activity);  // the other process may have written it
        rows.removeAllViews();
        switch (index) {
            case QUICK: showQuick(); break;
            case DISPLAY: showDisplay(); break;
            case GRAPHICS: showGraphics(); break;
            case PERFORMANCE: showPerformance(); break;
            case CONTROLS: showControls(); break;
            case SAVE_DATA: showSaveData(); break;
            case CHEATS: showCheats(); break;
            case TEXTURES: showTextures(); break;
            case STATES:
                if (stateRows != null) stateRows.fill(this);
                break;
            default:
                if (systemRows != null) systemRows.fill(this);
                break;
        }
        Look.restoreFocus(rows, focus);
        if (pendingChanged != null) pendingChanged.run();
    }

    /** Draws `index` again when it is the category on screen (a save state slot changed). */
    void refresh(int index) {
        if (section == index && rows.isAttachedToWindow()) show(index);
    }

    /** Runs after each draw: the in-game menu shows the restart-only settings that wait (pendingRestarts). */
    Runnable pendingChanged;

    /**
     * A setting read once when the game starts: the card already says so in red. It is saved now and
     * applies after Restart (beside Resume) or the next time the app opens.
     */
    private void confirmRestart(String name, String now, String before, Runnable revert) {
        changed();
    }

    // --- sections --------------------------------------------------------------------------------

    /**
     * The pause screen's Quick Settings: what a player changes mid-battle, each applied at once and each on
     * one line (‹ value › or a switch), so five fit beside the actions on a 360 dp tall phone. The mockup's
     * Volume has no Android setting yet (the game's mixer is only reachable from the desktop F10 bar).
     */
    private void showQuick() {
        final String[] distances = new String[AppSettings.CAMERA_DISTANCES.length];
        for (int i = 0; i < distances.length; ++i) distances[i] = AppSettings.cameraDistanceLabel(i);
        stepperRow(Tr.t("Camera Distance"), distances, settings.cameraDistance(), true,
                which -> settings.setCameraDistance(which));
        final float[] scales = AppSettings.RESOLUTION_SCALES;
        final String[] labels = new String[scales.length];
        for (int i = 0; i < scales.length; ++i) labels[i] = AppSettings.resolutionLabel(scales[i]);
        stepperRow(Tr.t("Render Resolution"), labels, resolutionIndex(settings), true,
                which -> settings.setResolutionScale(scales[which]));
        toggleRow(Tr.t("30 FPS Lock"), null, settings.fpsLock30(), on -> settings.setFpsLock30(on));
        heldToggle("show_fps", Tr.t("Performance Overlay"), null, settings.showFps(), on -> settings.setShowFps(on));
        if (settings.touchControls()) {
            // 0% too: the controls vanish but still work, and the gear stays as a faint outline.
            final String[] opacities = {"0%", "20%", "40%", "60%", "80%", "100%"};
            stepperRow(Tr.t("Touch Control Opacity"), opacities, opacityStep(settings), true,
                    which -> settings.setTouchOpacity(which / 5f));
        }
    }

    /** The stored touch opacity as one of the 0..100% steps of 20 (the editor's 5% steps go to the nearest). */
    private static int opacityStep(AppSettings settings) {
        final float stored = settings.touchOpacity();
        return stored <= 0f ? 0 : Math.max(1, Math.min(5, Math.round(stored * 5f)));
    }

    private void showDisplay() {
        choiceRow(Tr.t("Language"), Tr.t("The menus' language. Auto follows the phone's region: Indonesian "
                        + "in Indonesia, English elsewhere."),
                new String[] {Tr.t("Auto"), "English", "Bahasa Indonesia"}, settings.language(), true, which -> {
                    settings.setLanguage(which);
                    Tr.init(activity);
                    START_VALUES.clear();  // keyed by the translated names
                    PENDING.clear();
                    changed();  // drawn again in the new language
                    if (languageChanged != null) languageChanged.run();  // the tabs, title and buttons too
                }, false);
        choiceRow(Tr.t("Aspect Ratio"), Tr.t("The shape of the picture."),
                new String[] {Tr.t("Original 4:3"), "16:9", Tr.t("Fill Screen")}, settings.aspectMode(), true,
                which -> settings.setAspectMode(which));
        restart(null);
        toggleRow(Tr.t("Real Widescreen"), Tr.t("16:9 and Fill Screen show more of the field to the sides instead of "
                        + "stretching it. It also wakes more enemies, so slower phones run heavier and the sound "
                        + "can break up. On unless the Low-End preset is on. Off: stretched, as in 1.0."),
                settings.realWidescreen(), true, on -> {
                    settings.setRealWidescreen(on);
                    confirmRestart(Tr.t("Real Widescreen"), on ? "on" : "off", on ? "off" : "on",
                            () -> settings.setRealWidescreen(!on));
                }, false);
        restart(null);
        toggleRow(Tr.t("Proportional HUD"), Tr.t("16:9 and Fill Screen keep the HUD, text, menus and movies in their "
                        + "own shape instead of stretching them; bars and fades still reach the edges. Off: "
                        + "stretched to the screen."),
                settings.proportionalHud(), true, on -> {
                    settings.setProportionalHud(on);
                    confirmRestart(Tr.t("Proportional HUD"), on ? "on" : "off", on ? "off" : "on",
                            () -> settings.setProportionalHud(!on));
                }, false);
        resolutionRow();
        displayResolutionRow();
        cameraDistanceRow();
        heldToggle("show_fps", Tr.t("Performance Overlay"), Tr.t("A see-through bar at the top of the game with FPS and phone stats."),
                settings.showFps(), on -> settings.setShowFps(on));
        choiceRow(Tr.t("Overlay Style"), settings.showFps()
                        ? Tr.t("Bar: one see-through bar at the top centre. Minimal: no bar, the FPS large in the "
                                + "top left with the other items under it.")
                        : Tr.t("Turn Performance Overlay on to choose."),
                new String[] {Tr.t("Bar"), Tr.t("Minimal")}, settings.overlayStyle(), settings.showFps(),
                which -> settings.setOverlayStyle(which));
        final String[] items = {Tr.t("FPS"), Tr.t("CPU %"), Tr.t("GPU %"), Tr.t("Battery"), Tr.t("Temperature °C"), Tr.t("Details (ms, draws, RAM)"),
                Tr.t("Frametime Graph")};
        final int mask = settings.overlayItems();
        final boolean[] lit = new boolean[items.length];
        for (int i = 0; i < 6; ++i) lit[i] = (mask & (1 << i)) != 0;
        lit[6] = settings.frameGraph();
        multiRow(Tr.t("Overlay Items"), settings.showFps()
                        ? Tr.t("Tap to show or hide each one. FPS counts the frames the game really draws a second. "
                                + "CPU is how busy the game's thread is: near 100% means the phone's CPU is the limit. "
                                + "Temperature adds °C to CPU, GPU and Battery.")
                        : Tr.t("Turn Performance Overlay on to choose."),
                items, lit, settings.showFps(), which -> {
                    if (which == 6) settings.setFrameGraph(!settings.frameGraph());
                    else settings.setOverlayItems(settings.overlayItems() ^ (1 << which));
                });
    }

    /** Render Resolution, shared with the launcher's quick settings. */
    void resolutionRow() {
        final float[] scales = AppSettings.RESOLUTION_SCALES;
        final String[] labels = new String[scales.length];
        final int selected = resolutionIndex(settings);
        for (int i = 0; i < scales.length; ++i) labels[i] = AppSettings.resolutionLabel(scales[i]);
        sliderRow(Tr.t("Render Resolution"), Tr.t("How sharp the 3D picture is. 1× draws the Wii's 480 lines; higher "
                        + "is sharper and works the GPU harder. Match screen draws at the screen's own size."),
                labels, selected, true, which -> settings.setResolutionScale(scales[which]));
    }

    /** Not held by the Low-End preset: the player may change it. */
    private boolean free(String key) {
        return !settings.lowEndHolds(key);
    }

    /** `about`, plus why it cannot be changed while the Low-End preset holds it. */
    private String held(String key, String about) {
        if (free(key)) return about;
        return about == null ? heldNote() : about + "\n" + heldNote();
    }

    private static String heldNote() {
        return Tr.t("Set by the Preset: turn the preset off to change it.");
    }

    /** A toggle the Low-End preset may hold: then it shows its value, dimmed, and cannot be tapped. */
    private void heldToggle(String key, String title, String about, boolean on, Toggle toggle) {
        if (free(key)) toggleRow(title, about, on, toggle);
        else card(title, held(key, about), toggleMark(on), false, false);
    }

    /** The real screen size (the app's own metrics leave out the system bars). */
    static DisplayMetrics screenMetrics(Activity activity) {
        final DisplayMetrics m = new DisplayMetrics();
        activity.getWindowManager().getDefaultDisplay().getRealMetrics(m);
        return m;
    }

    /** Lines of the picture sent to the screen: Display Resolution when it is below the screen's. */
    static int outputLines(Activity activity, AppSettings settings) {
        final DisplayMetrics m = screenMetrics(activity);
        final int shortSide = Math.min(m.widthPixels, m.heightPixels);
        final int lines = settings.displayLines();
        return lines > 0 && lines < shortSide * 0.95f ? lines : shortSide;
    }

    static int resolutionIndex(AppSettings settings) {
        final float[] scales = AppSettings.RESOLUTION_SCALES;
        for (int i = 0; i < scales.length; ++i) {
            if (scales[i] <= 0f ? settings.resolutionScale() <= 0f
                    : Math.abs(scales[i] - settings.resolutionScale()) < 0.01f) {
                return i;
            }
        }
        return 3;
    }


    static final String[] UPSCALERS = {"Off", "FSR Light", "FSR Full", "SGSR"};

    /** Display Resolution: the size of the picture the game sends to the screen (GameActivity). */
    private void displayResolutionRow() {
        final int[] lines = AppSettings.DISPLAY_LINES;
        final String[] labels = new String[lines.length];
        int selected = 0;
        for (int i = 0; i < lines.length; ++i) {
            labels[i] = lines[i] == 0 ? Tr.t("Screen") : lines[i] + "p";
            if (lines[i] == settings.displayLines()) selected = i;
        }
        final DisplayMetrics m = screenMetrics(activity);
        final int shortSide = Math.min(m.widthPixels, m.heightPixels);
        // Applied while playing too: the surface is resized at once (GameActivity.applyDisplayResolution).
        choiceRow(Tr.t("Display Resolution"), held("display_lines", Tr.t("The picture the game sends to the screen, which stretches it "
                        + "for free. Lower takes GPU work off every frame, menus too: steadier fps on a slow "
                        + "phone, blurrier picture. This screen: ") + Math.max(m.widthPixels, m.heightPixels)
                        + "×" + shortSide + Tr.t(" (a size at or above it changes nothing).")),
                labels, selected, free("display_lines"), which -> settings.setDisplayLines(lines[which]));
    }

    /** Off / FSR Light / FSR Full / SGSR, shared with the launcher's quick settings. */
    void upscalerRow() {
        final String[] labels = new String[UPSCALERS.length];
        for (int i = 0; i < labels.length; ++i) labels[i] = Tr.t(UPSCALERS[i]);
        choiceRow(Tr.t("Upscaler"), held("fsr_on", Tr.t("Keeps a picture rendered below the screen's resolution sharp when it is "
                        + "stretched. FSR Light sharpens it and costs almost nothing. FSR Full adds FSR1's edge-aware "
                        + "upscale: sharpest, but several ms on a small phone GPU. SGSR: Qualcomm's edge-aware "
                        + "upscale in one pass, lighter than FSR Full.")),
                labels, settings.fsr(), free("fsr_on"), which -> settings.setFsr(which));
    }

    private void showGraphics() {
        upscalerRow();
        choiceRow(Tr.t("Texture Detail"), held("texture_filter", Tr.t("Keeps the ground, walls and characters sharp at low Render "
                        + "Resolution and when seen at an angle. Sharpest costs a little more on a small phone GPU.")),
                new String[] {Tr.t("Original"), Tr.t("Sharp"), Tr.t("Sharpest")}, settings.textureFilter(),
                free("texture_filter"),
                which -> settings.setTextureFilter(which));
        restart(null);
        choiceRow(Tr.t("Graphics Compatibility"), Tr.t("Fixes for phone GPUs whose drivers break the 3D models "
                        + "(scrambled textures, stretched characters). Auto uses them where needed."),
                new String[] {Tr.t("Auto"), Tr.t("On"), Tr.t("Off")}, settings.gpuCompat(), true,
                which -> settings.setGpuCompat(which));
        restart(null);
        // Only the renderers that run on the GPU driver chosen below (GpuDrivers.rendererRuns): with a
        // driver the player installed, the game works on that driver alone.
        final java.util.List<Integer> renderers = new java.util.ArrayList<>();
        final java.util.List<String> rendererNames = new java.util.ArrayList<>();
        int rendererIndex = 0;
        for (int which : AppSettings.RENDERER_ORDER) {
            if (!GpuDrivers.rendererRuns(activity, settings, which)) continue;
            if (which == GpuDrivers.effectiveRenderer(activity, settings)) rendererIndex = renderers.size();
            renderers.add(which);
            rendererNames.add(Tr.t(AppSettings.rendererName(which)));
        }
        final GpuDrivers.Driver activeDriver = GpuDrivers.find(activity, settings.gpuDriver());
        choiceRow(Tr.t("Renderer"), Tr.t("Auto picks one for this phone (the Vulkan renderer on most). Vulkan: the game talks to the "
                        + "Vulkan driver directly. WebGPU 1.2: the WebGPU (Dawn) renderer of this version. WebGPU 1.0: "
                        + "the renderer of version 1.0, which some phones run smoother; it has none of the renderer "
                        + "changes made after 1.0, so the GPU-time Dynamic Resolution does "
                        + "nothing there (not on PowerVR, Adreno 5xx or Android 10: they use Auto). OpenGL ES "
                        + "(Experimental): WebGPU on OpenGL ES, for phones whose Vulkan driver shows a black screen or "
                        + "closes the game.")
                        + (activeDriver == null ? "" : " " + Tr.t("With an installed GPU driver, only the renderers "
                        + "that run on it are listed (never OpenGL ES: the driver is Vulkan only).")),
                rendererNames.toArray(new String[0]), rendererIndex,
                true, index -> {
                    final int which = renderers.get(index);
                    final int before = settings.renderer();
                    settings.setRenderer(which);
                    confirmRestart(Tr.t("Renderer"), AppSettings.rendererName(which), AppSettings.rendererName(before),
                            () -> settings.setRenderer(before));
                }, false);
        showGpuDrivers();
    }

    /** System's report tools: recording, share a run's log, the device info, reset and clear. */
    void reportRows(boolean gameRunning) {
        recordQualityRow();
        recordingAudioRow();
        logRows();
        resetRow(gameRunning);
    }

    /** The in-app recorder's size and frame rate (GameRecorder; Record is on the pause screen). */
    void recordQualityRow() {
        final String[] qualities = new String[GameRecorder.QUALITIES.length];
        for (int i = 0; i < qualities.length; ++i) {
            qualities[i] = GameRecorder.QUALITIES[i][0] + "p · " + GameRecorder.QUALITIES[i][1] + " FPS";
        }
        choiceRow(Tr.t("Recording Quality"), Tr.t("Record (on the pause screen) saves the game's own picture and "
                        + "sound to Movies/") + GameInfo.HOME + Tr.t(", without the touch buttons. 60 FPS and 1080p "
                        + "make bigger files."),
                qualities, settings.recordQuality(), true, which -> settings.setRecordQuality(which));
    }

    void recordingAudioRow() {
        restart(null);  // read once as the game starts (its audio path)
        toggleRow(Tr.t("Recording-Friendly Audio"), Tr.t("For screen recordings: some phones play the game's sound "
                        + "on a fast path that recordings miss, so the video comes out silent. On keeps the sound on "
                        + "the regular path, with a little more delay."),
                settings.recordingAudio(), on -> settings.setRecordingAudio(on));
    }

    /** Share Log and Device Info: what a problem report needs. */
    void logRows() {
        final boolean files = AppFiles.hasFileAccess(activity);
        actionRow(Tr.t("Share Log"), files
                        ? Tr.t("Sends the log of the game runs you pick (the one that crashed first) with the device "
                                + "info, as one zip: to Discord, Telegram, WhatsApp or anywhere else.")
                        : Tr.t("Needs \"All files access\" for this app, to read the logs."),
                files ? Tr.t("Share") : null, () -> LogShare.show(activity));
        actionRow(Tr.t("Device Info"), LogShare.deviceInfo(activity).trim(), Tr.t("Copy"),
                () -> LogShare.copyDeviceInfo(activity));
    }

    void resetRow(boolean gameRunning) {
        final String about = Tr.t("Reset all settings, clear the HD texture and shader caches, "
                + "the testing options or the logs, in one place.");
        if (gameRunning && inGame) {
            // Its files are in use while the game runs: say where it is instead of a button that only says so.
            valueRow(Tr.t("Reset and Clear"), null, about + "\n" + Tr.t("On the start screen with the game closed: "
                    + "Help and Log > Reset and Clear."), Tr.t("Choose"), false, null);
            return;
        }
        actionRow(Tr.t("Reset and Clear"), about, Tr.t("Choose"), () -> {
            if (gameRunning && activity instanceof LauncherActivity) {
                // The game waits in the background: end it first (asked), then the choices.
                new Sheet(activity, Tr.t("End the game first?"), Tr.t("The game is still running in the background "
                        + "and uses these files. Progress since your last save is lost."))
                        .action(Tr.t("End Game"), null, true, true, () -> {
                            ((LauncherActivity) activity).endGame();
                            DevTools.showReset(activity, false, () -> show(section));
                        })
                        .action(Tr.t("Cancel"), null, false, false, null)
                        .show();
                return;
            }
            DevTools.showReset(activity, gameRunning, () -> show(section));
        });
    }

    /** The testing options in env.txt (DevTools), for what the developer asks a tester to try. */
    void testingRow() {
        final boolean files = AppFiles.hasFileAccess(activity);
        final int on = files ? DevTools.activeEnvCount() : 0;
        valueRow(Tr.t("Testing Options"), files ? (on == 0 ? Tr.t("None on")
                        : String.format(java.util.Locale.ROOT, Tr.t("%d on"), on)) : null,
                files ? Tr.t("Settings the developer asks you to try. They apply the next time the game starts.")
                        : Tr.t("Needs \"All files access\" for this app, to read ") + "env.txt.",
                files ? Tr.t("Open") : null, files, () -> DevTools.showOptions(activity, () -> show(section)));
    }

    /** The people behind this build, in one line: the System rows' Credits value. */
    static final String CREDITS_LINE = "xu@shiinobu · hikki@datfooldive · DeZer04";

    /** The credits sheet: the game's System tab and the start screen's Credits. */
    static void showCredits(Activity activity) {
        new Sheet(activity, Tr.t("Credits"), null)
                .paragraph(Tr.t("Port by xu@shiinobu, continuing the work of WitherBlitz with the help of "
                        + "WiiCompiled's code."))
                .paragraph(Tr.t("Optimized Android build by DeZer04: performance work, save states, mods and "
                        + "gamepads, and the Indonesian translation patch."))
                .paragraph(Tr.t("Menu and touch button design, and the Unlock All idea, by hikki@datfooldive."))
                .paragraph(Tr.t("Based on NSMB-Wii-Multiplayer-Recompilation and WiiCompiled (GPLv3). "
                        + "Renderer techniques studied from Dolphin (GPLv2+)."))
                .note(Tr.t("Touch control icons from game-icons.net by Lorc, Delapouite and contributors "
                        + "(CC BY 3.0)."))
                .note(Tr.t("Start screen fonts: Shippori Mincho B1, Zen Kaku Gothic New and Yuji Syuku "
                        + "(SIL Open Font License 1.1)."))
                .action(Tr.t("Close"), null, true, false, null)
                .show();
    }

    /** Everything about the game's mods and textures: mod packages, texture packs, dump, the key report, HD Textures. */
    private void showTextures() {
        showFileMods();
        group(Tr.t("Texture Mods"));
        showCustomTextures();
        if (inGame && resumeGame != null && AppFiles.hasFileAccess(activity)) {
            group(Tr.t("Texture Creator"));
            showTextureCreator();
        }
        group(Tr.t("Mod Tools"));
        showTextureTools();
        group(Tr.t("HD Textures"));
        showHdTextures();
    }

    /**
     * In the game: what a skin maker presses most. Pause on the hero, save what is on screen, edit the PNGs
     * into a mod, reload (TextureTools; the steps are in Textures/README.txt).
     */
    private void showTextureCreator() {
        actionRow(Tr.t("Save On-Screen Textures"), Tr.t("Closes the menu and saves every texture of the "
                        + "next frames as a PNG, with an index.txt (most used first), to Textures/Dump/Snapshot_<date>. "
                        + "Pause on your hero first."),
                Tr.t("Save"), () -> TextureTools.snapshot(activity, resumeGame));
        actionRow(Tr.t("Reload Textures"), settings.customTextures()
                        ? Tr.t("Reads the ticked mods again, ticks changed below too, so an edited PNG shows "
                                + "without a restart.")
                        : Tr.t("Turn Custom Textures on to choose."),
                settings.customTextures() ? Tr.t("Reload") : null,
                () -> TextureTools.reload(activity, settings, resumeGame));
    }

    /** Texture Size: large textures of the mods shrunk as they load. */
    private void showTextureScale() {
        final int[] scales = AppSettings.TEXTURE_SCALES;
        int selected = 0;
        for (int i = 0; i < scales.length; ++i) if (scales[i] == settings.textureScale()) selected = i;
        restart(null);
        choiceRow(Tr.t("Texture Size"), Tr.t("For the textures of mods: smaller ones take less GPU memory (RAM on "
                        + "a phone) and upload faster; reading the files takes as long. 2x stays sharp, 1x is the "
                        + "game's own size."),
                new String[] {Tr.t("Full"), "2x", "1x"}, selected, true,
                which -> settings.setTextureScale(scales[which]));
    }

    /**
     * The HD cache size, counted (or the cache deleted) off the UI thread: it holds thousands of files on
     * shared storage, and walking them on every redraw made the section stutter. -1: not counted yet.
     */
    private static long hdCacheBytes = -1;
    private static boolean hdBusy;

    private void hdCacheWork(java.io.File dir, boolean clear) {
        if (hdBusy) return;
        hdBusy = true;
        new Thread(() -> {
            if (clear) AppFiles.deleteRecursively(dir);
            final long bytes = clear ? 0 : AppFiles.folderSize(dir);
            activity.runOnUiThread(() -> {
                hdBusy = false;
                hdCacheBytes = bytes;
                if (section == TEXTURES && !activity.isFinishing()) show(section);
            });
        }, "hd-cache-size").start();
    }

    /** HD Textures: upscaled while playing, with their storage and cache. */
    private void showHdTextures() {
        restart(null);
        choiceRow(Tr.t("HD Textures"), held("hd_textures", Tr.t("Makes the game's textures twice as sharp: each one is upscaled in the "
                        + "background the first time it appears (blurry, then sharp) and kept for next time. Uses "
                        + "more RAM and storage.")
                        + (weakPhone() ? Tr.t(" This phone has little RAM or renders below 1x: the gain is small.") : "")),
                new String[] {Tr.t("Off"), Tr.t("Live")}, settings.hdTextures(), free("hd_textures"), which -> {
                    final int before = settings.hdTextures();
                    settings.setHdTextures(which);
                    confirmRestart(Tr.t("HD Textures"), which == 1 ? Tr.t("Live") : "off", before == 1 ? Tr.t("Live") : "off",
                            () -> settings.setHdTextures(before));
                }, false);
        final int[] sizes = AppSettings.HD_CACHE_SIZES;
        int size = 1;
        for (int i = 0; i < sizes.length; ++i) if (sizes[i] == settings.hdCacheMb()) size = i;
        restart(null);
        choiceRow(Tr.t("HD Texture Storage"), settings.hdTextures() != 0
                        ? Tr.t("The most storage the sharper textures may take; once full, no new ones are made.")
                        : Tr.t("Turn HD Textures on to choose."),
                new String[] {Tr.t("512 MB"), Tr.t("1 GB"), Tr.t("2 GB")}, size, settings.hdTextures() != 0,
                which -> settings.setHdCacheMb(sizes[which]));
        final java.io.File hdCache = AppFiles.hdCacheDir();
        if (hdCache != null && hdCacheBytes < 0) hdCacheWork(hdCache, false);
        final long used = Math.max(0, hdCacheBytes);
        valueRow(Tr.t("HD Texture Cache"), hdCache == null ? "–"
                        : hdBusy || hdCacheBytes < 0 ? "…"
                        : String.format(java.util.Locale.ROOT, "%.0f MB", used / 1048576.0),
                used > 0 && !hdBusy && !inGame ? Tr.t("Clear") : null, this::confirmClearHdCache);
    }

    /** What the game loaded per mod (Textures/Loaded.txt), read each time the Textures tab is shown. */
    private java.util.Map<String, TexturePacks.Used> used = new java.util.HashMap<>();

    /** Texture mods from the Textures folder: on or off, what was found, then each mod ticked and put in order. */
    private void showCustomTextures() {
        final String folder = folderName("Textures");
        final boolean files = AppFiles.hasFileAccess(activity);
        restart(null);
        toggleRow(Tr.t("Custom Textures"), null, settings.customTextures(), files, on -> settings.setCustomTextures(on));
        if (!files) {
            note(Tr.t("Needs \"All files access\" for this app, to read ") + folder + ".", Ui.WARNING);
            return;
        }
        final java.io.File root = AppFiles.textureDir();
        final java.util.List<TexturePacks.Pack> packs = TexturePacks.load(settings, root);
        final boolean enabled = settings.customTextures();
        used = TexturePacks.used(root);
        TexturePacks.countMissing(activity, root, packs, () -> {
            if (section == TEXTURES) show(section);
        });
        final java.util.Map<String, Integer> overridden = TexturePacks.overridden(packs);
        showTextureStatus(packs, overridden, enabled, folder);

        // The order and the ticks apply when the game starts again: in the game the heading says so.
        group(Tr.t("Texture Mod Folders") + (inGame ? " · " + Tr.t("Restart").toUpperCase(java.util.Locale.ROOT) : ""));
        if (packs.isEmpty()) {
            note(Tr.t("No mods yet. Put each mod in its own folder in ") + folder + Tr.t(" (how: README.txt there)."),
                    Ui.SECONDARY);
        } else {
            note(Tr.t("Tap a mod to tick it, i for what was found in it. The higher mod wins when two change the "
                    + "same texture."), Ui.MUTED);
        }
        for (int i = 0; i < packs.size(); ++i) packRow(packs, i, enabled, overridden);
        if (packs.size() > 1) {
            final LinearLayout bulk = new LinearLayout(activity);
            for (int on = 1; on >= 0; --on) {
                final boolean tick = on == 1;
                final String label = tick ? Tr.t("Tick all") : Tr.t("Untick all");
                final View.OnClickListener click = v -> {
                    for (TexturePacks.Pack p : packs) p.on = tick;
                    TexturePacks.save(settings, packs);
                    changed();
                };
                final TextView chip = Look.outline(activity, label, Look.TEXT2, Look.BORDER, enabled ? click : null);
                if (!enabled) {
                    chip.setAlpha(0.4f);
                    chip.setFocusable(false);
                }
                final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, dp(Look.TOUCH), 1f);
                if (!tick) params.leftMargin = dp(8);
                bulk.addView(chip, params);
            }
            bulk.setPadding(dp(8), 0, dp(8), 0);
            rows.addView(bulk, Ui.matchWidth(dp(8)));
        }
        valueRow(Tr.t("Mods Folder"), folder, Tr.t("Rescan"), () -> TexturePacks.recount());
        actionRow(Tr.t("Import Mod (.zip)"), Tr.t("A texture mod shared as a .zip: unpacked into its own "
                        + "folder here, then shown above, not ticked."),
                Tr.t("Import"), () -> TextureImport.start(activity, this::changed));
        showTextureScale();
    }

    /**
     * The mod packages (.b2hmod, Mods): ticked and ordered here like the texture mods, built into the game's layer when
     * it starts again (ModsPage.prepare); installed and removed on the launcher's Mods page.
     */
    private void showFileMods() {
        group(Tr.t("Mods") + (inGame ? " · " + Tr.t("Restart").toUpperCase(java.util.Locale.ROOT) : ""));
        if (!AppFiles.hasFileAccess(activity)) {
            note(Tr.t("Needs \"All files access\" for this app, to read ") + folderName("Mods") + ".", Ui.WARNING);
            return;
        }
        final Mods.Plan plan = Mods.plan(activity, settings);
        final java.util.List<String> onNames = new java.util.ArrayList<>();
        for (Mods.Entry e : plan.entries) if (e.on) onNames.add(e.mod.name());
        if (inGame) trackRestart(Tr.t("Mods"), onNames.isEmpty() ? Tr.t("None") : String.join(", ", onNames));
        final java.util.Map<String, java.util.List<String>> warnings = Mods.warnings(activity, plan);
        if (plan.entries.isEmpty()) {
            note(manageMods != null ? Tr.t("No mods installed yet.")
                    : Tr.t("No mods installed yet: install them on the app's first page, Textures and Mods."), Ui.SECONDARY);
        } else {
            note(Tr.t("Tap a mod to turn it on or off, i for details. The higher mod wins when two change the same "
                    + "part."), Ui.MUTED);
        }
        for (int i = 0; i < plan.entries.size(); ++i) {
            fileModRow(plan.entries, i, warnings.get(plan.entries.get(i).mod.id));
        }
        if (manageMods != null) {
            actionRow(Tr.t("Install Mods"), Tr.t("Install, update or remove mods (.b2hmod)."), Tr.t("Open"), manageMods);
        }
    }

    /** One mod package: its tick, name, version or what keeps it from working, i for details, arrows for the order. */
    private void fileModRow(java.util.List<Mods.Entry> entries, int index, java.util.List<String> warnings) {
        final Mods.Entry entry = entries.get(index);
        final boolean warn = entry.on && warnings != null && !warnings.isEmpty();
        final String status = warn ? "⚠ " + warnings.get(0)
                : entry.on ? (entry.mod.version().isEmpty() ? Tr.t("On") : "v" + entry.mod.version()) : Tr.t("Off");
        final LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(8), dp(6), dp(4), dp(6));
        row.setMinimumHeight(dp(Look.TOUCH));
        row.addView(Look.tick(activity, entry.on));
        final LinearLayout words = new LinearLayout(activity);
        words.setOrientation(LinearLayout.VERTICAL);
        final TextView name = Look.bold(activity, entry.mod.name(), 14, Look.WASHI);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.END);
        words.addView(name);
        final TextView state = Look.text(activity, status, 12, tone(warn ? Ui.WARNING : Ui.SECONDARY));
        state.setMaxLines(2);
        state.setEllipsize(android.text.TextUtils.TruncateAt.END);
        words.addView(state);
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(10);
        row.addView(words, wordsParams);
        final TextView about = Look.small(activity, "i", Look.TEXT2, Look.BORDER,
                v -> ModsPage.showDetails(activity, entry.mod, warnings, null));
        about.setMinWidth(dp(44));
        about.setContentDescription(Tr.t("Details"));
        row.addView(about);
        for (int dir = -1; dir <= 1; dir += 2) {
            final int to = index + dir;
            final boolean can = to >= 0 && to < entries.size();
            final TextView arrow = Look.small(activity, dir < 0 ? "▲" : "▼", Look.TEXT2, Look.BORDER, can ? v -> {
                java.util.Collections.swap(entries, index, to);
                Mods.save(settings, entries);
                changed();
            } : null);
            arrow.setMinWidth(dp(44));
            arrow.setContentDescription(dir < 0 ? Tr.t("Move up") : Tr.t("Move down"));
            if (!can) {
                arrow.setAlpha(0.4f);
                arrow.setFocusable(false);
            }
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            params.leftMargin = dp(4);
            row.addView(arrow, params);
        }
        row.setBackground(Look.touch(activity, android.graphics.Color.TRANSPARENT, 0));
        Look.focusable(row, v -> {
            entry.on = !entry.on;
            Mods.save(settings, entries);
            changed();
        });
        if (!entry.on) words.setAlpha(0.6f);
        rows.addView(row, Ui.matchWidth(0));
    }

    /** A restart-only value drawn outside a card (the mod packages): counted in the footer once it changes. */
    private static void trackRestart(String title, String value) {
        final String before = START_VALUES.computeIfAbsent(title, k -> value);
        if (!before.equals(value)) PENDING.put(title, before + " → " + value);
        else PENDING.remove(title);
    }

    /** One line of what the ticked mods add up to, then each problem found, in the warning colour. */
    private void showTextureStatus(java.util.List<TexturePacks.Pack> packs, java.util.Map<String, Integer> overridden,
                                   boolean enabled, String folder) {
        int on = 0, textures = 0, conflicts = 0, empty = 0, notSeen = 0, unreadable = 0, loaded = 0, failed = 0;
        String failedSample = null;
        long bytes = 0;
        boolean scanned = true;
        for (TexturePacks.Pack p : packs) {
            final TexturePacks.Info i = TexturePacks.info(p.name);
            if (i == null) {
                scanned = false;
                continue;
            }
            if (!p.on) continue;
            ++on;
            textures += i.valid - i.duplicates;
            bytes += i.bytes;
            if (i.valid == 0) ++empty;
            if (i.seen == 0 && i.valid > 0) ++notSeen;
            unreadable += i.unreadable;
            final TexturePacks.Used u = used.get(p.name);
            if (u != null) {
                loaded += u.ok;
                failed += u.failed;
                if (failedSample == null) failedSample = u.failedSample;
            }
            final Integer n = overridden.get(p.name);
            if (n != null) conflicts += n;
        }
        final String summary;
        if (!scanned) summary = Tr.t("Checking the mods…");
        else if (!enabled) summary = Tr.t("Off: the game uses its own textures.");
        else if (on == 0) summary = Tr.t("No mod ticked: the game uses its own textures.");
        else summary = String.format(java.util.Locale.ROOT, Tr.t("%d mods on, %d textures, %s"), on,
                    textures - conflicts, megabytes(bytes));
        note(summary, Ui.SECONDARY);
        if (!scanned) return;
        if (enabled && on > 0) {
            if (loaded > 0) {
                note(String.format(java.util.Locale.ROOT, inGame ? Tr.t("✓ In game now: %d textures replaced so far.")
                        : Tr.t("✓ Last time in game: %d textures replaced."), loaded), Ui.SUCCESS);
            } else {
                note(inGame ? Tr.t("In game now: no texture replaced yet (they load when the game shows them).")
                        : Tr.t("Not used in game yet: start the game, and the mods' textures load as they show."),
                        Ui.MUTED);
            }
        }
        for (String zip : TexturePacks.archives()) {
            note("⚠ " + zip + Tr.t(" is still packed: unpack it into its own folder in ") + folder
                    + Tr.t(", then Rescan."), Ui.WARNING);
        }
        if (!enabled) return;
        if (failed > 0) note(String.format(java.util.Locale.ROOT, Tr.t("⚠ %d textures could not be read by the game, "
                + "for example %s: tap i on its mod."), failed, failedSample), Ui.WARNING);
        if (unreadable > 0) note(String.format(java.util.Locale.ROOT, Tr.t("⚠ %d files are neither PNG nor DDS inside "
                + "(often a JPEG renamed): the game skips them."), unreadable), Ui.WARNING);
        if (empty > 0) note(Tr.t("⚠ A ticked mod has no texture the game can use: tap i on it."), Ui.WARNING);
        if (notSeen > 0) note(Tr.t("⚠ A ticked mod matches none of the textures in Dump: it may be for another "
                + "game or version (this one is RBSJ08)."), Ui.WARNING);
        if (conflicts > 0) note(String.format(java.util.Locale.ROOT, Tr.t("%d textures are in more than one ticked "
                + "mod: the higher mod's are used."), conflicts), Ui.MUTED);
        final long ram = DeviceProfile.ramMb(activity);
        if (ram > 0 && bytes / 1048576 > ram / 4) {
            note(Tr.t("⚠ The ticked mods are large for this phone's RAM: loading can stutter, or the system can "
                    + "close the game. Untick some, or use a smaller pack."), Ui.WARNING);
        }
    }

    private static String megabytes(long bytes) {
        return bytes >= 1024L * 1048576
                ? String.format(java.util.Locale.ROOT, "%.1f GB", bytes / 1073741824.0)
                : String.format(java.util.Locale.ROOT, "%.0f MB", Math.ceil(bytes / 1048576.0));
    }

    /** One mod: its tick, name, what was found, i for details, and arrows to move it up or down the order. */
    private void packRow(java.util.List<TexturePacks.Pack> packs, int index, boolean enabled,
                         java.util.Map<String, Integer> overridden) {
        final TexturePacks.Pack pack = packs.get(index);
        final boolean loose = pack.name.equals(TexturePacks.LOOSE);
        final TexturePacks.Info info = TexturePacks.info(pack.name);
        final Integer lost = overridden.get(pack.name);
        final String status;
        int color = Ui.SECONDARY;
        if (info == null) {
            status = "…";
        } else if (info.valid == 0) {
            status = info.unreadable > 0 ? Tr.t("⚠ unreadable files") : Tr.t("⚠ no valid names");
            color = Ui.WARNING;
        } else if (pack.on && enabled && used.containsKey(pack.name) && used.get(pack.name).failed > 0) {
            status = String.format(java.util.Locale.ROOT, Tr.t("⚠ %d failed"), used.get(pack.name).failed);
            color = Ui.WARNING;
        } else if (pack.on && enabled && used.containsKey(pack.name) && used.get(pack.name).ok > 0) {
            status = String.format(java.util.Locale.ROOT, Tr.t("✓ %d in use"), used.get(pack.name).ok);
            color = Ui.SUCCESS;
        } else if (pack.on && enabled && info.seen == 0) {
            status = Tr.t("⚠ not this game?");
            color = Ui.WARNING;
        } else if (pack.on && enabled && lost != null && lost > 0) {
            status = String.format(java.util.Locale.ROOT, Tr.t("%d files, %d covered"), info.valid, lost);
        } else {
            status = String.format(java.util.Locale.ROOT, Tr.t("%d files"), info.valid);
        }
        final View.OnClickListener flip = v -> {
            pack.on = !pack.on;
            TexturePacks.save(settings, packs);
            changed();
        };
        // Two lines on a narrow phone: the tick, name and buttons, then what was found under the name.
        final LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(8), dp(6), dp(4), dp(6));
        row.setMinimumHeight(dp(Look.TOUCH));
        row.addView(Look.tick(activity, pack.on && enabled));
        final LinearLayout words = new LinearLayout(activity);
        words.setOrientation(LinearLayout.VERTICAL);
        final TextView name = Look.bold(activity, loose ? Tr.t("(Loose files)") : pack.name, 14, Look.WASHI);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        words.addView(name);
        words.addView(Look.text(activity, status, 12, tone(color)));
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(10);
        row.addView(words, wordsParams);
        final TextView about = Look.small(activity, "i", Look.TEXT2, Look.BORDER,
                info != null ? v -> showPackInfo(pack, lost) : null);
        about.setMinWidth(dp(44));
        about.setContentDescription(Tr.t("What was found"));
        if (info == null) about.setAlpha(0.4f);
        row.addView(about);
        for (int dir = -1; dir <= 1; dir += 2) {
            final int to = index + dir;
            final boolean can = enabled && to >= 0 && to < packs.size();
            final TextView arrow = Look.small(activity, dir < 0 ? "▲" : "▼", Look.TEXT2, Look.BORDER, can ? v -> {
                java.util.Collections.swap(packs, index, to);
                TexturePacks.save(settings, packs);
                changed();
            } : null);
            arrow.setMinWidth(dp(44));
            arrow.setContentDescription(dir < 0 ? Tr.t("Move up") : Tr.t("Move down"));
            if (!can) {
                arrow.setAlpha(0.4f);
                arrow.setFocusable(false);
            }
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            params.leftMargin = dp(4);
            row.addView(arrow, params);
        }
        if (enabled) {
            row.setBackground(Look.touch(activity, android.graphics.Color.TRANSPARENT, 0));
            Look.focusable(row, flip);
        } else {
            words.setAlpha(0.4f);
        }
        rows.addView(row, Ui.matchWidth(0));
    }

    /** What the scan found in one mod, and what each problem means. */
    private void showPackInfo(TexturePacks.Pack pack, Integer lost) {
        final TexturePacks.Info i = TexturePacks.info(pack.name);
        if (i == null) return;
        final boolean loose = pack.name.equals(TexturePacks.LOOSE);
        final Sheet sheet = new Sheet(activity, loose ? Tr.t("(Loose files)") : pack.name, null);
        sheet.paragraph(String.format(java.util.Locale.ROOT, Tr.t("%d textures the game can use (%s), %d of them .dds."),
                i.valid, megabytes(i.bytes), i.dds));
        final TexturePacks.Used u = used.get(pack.name);
        if (u != null && u.ok > 0) {
            sheet.paragraph(String.format(java.util.Locale.ROOT, inGame ? Tr.t("%d of them are in use in the game now.")
                    : Tr.t("%d of them were used the last time in game."), u.ok));
        } else if (pack.on && settings.customTextures()) {
            sheet.paragraph(Tr.t("None used in game yet: a texture loads when the game shows it."));
        } else {
            sheet.paragraph(Tr.t("Not ticked, so the game does not use it."));
        }
        if (u != null && u.failed > 0) {
            sheet.warning(String.format(java.util.Locale.ROOT, Tr.t("%d could not be read by the game"), u.failed),
                    Tr.t("The file is damaged or not a real PNG or DDS. For example:") + " " + u.failedSample);
        }
        if (i.unreadable > 0) {
            sheet.warning(String.format(java.util.Locale.ROOT, Tr.t("%d files are neither PNG nor DDS inside"),
                    i.unreadable), Tr.t("Often a JPEG renamed to .png or .dds. Save it again as PNG. For example:")
                    + " " + i.unreadableSample);
        }
        if (i.renamed > 0) {
            sheet.note(String.format(java.util.Locale.ROOT, Tr.t("%d .dds files are PNG images inside (renamed): "
                    + "they are read as PNG, which is fine."), i.renamed));
        }
        if (i.seen >= 0) {
            sheet.paragraph(String.format(java.util.Locale.ROOT, Tr.t("%d of them were seen in Dump (textures the game "
                    + "has shown on this phone)."), i.seen));
        }
        if (lost != null && lost > 0) {
            sheet.paragraph(String.format(java.util.Locale.ROOT, Tr.t("%d are also in a mod above this one, so "
                    + "that mod's are used. Move this mod up to use its own."), lost));
        }
        if (i.duplicates > 0) {
            sheet.paragraph(String.format(java.util.Locale.ROOT, Tr.t("%d textures are in this mod twice (a .png and "
                    + "a .dds, or two folders): only one of each is used."), i.duplicates));
        }
        if (i.bad > 0) {
            sheet.warning(String.format(java.util.Locale.ROOT, Tr.t("%d images with names the game cannot match"),
                    i.bad), Tr.t("Names must look like tex1_64x64_1a2b3c4d5e6f7a8b_5.png (Dolphin style, made by "
                    + "Dump Textures). For example:") + " " + i.badSample);
        }
        if (i.valid > 0 && i.seen == 0) {
            sheet.warning(Tr.t("Not seen in this game"), Tr.t("None of its names are in Dump. Maybe it is made for "
                    + "another game or version (this one is Wii NTSC-J RBSJ08), or Dump only has a few textures yet."));
        }
        if (i.dds > 0) {
            sheet.note(Tr.t("On a GPU without BC textures (most Mali) the .dds files are unpacked while loading: "
                    + "they work, with more loading time."));
        }
        sheet.action(Tr.t("Close"), null, true, false, null).show();
    }

    /** Tools for pack makers and testers: texture dump and the texture key report. */
    private void showTextureTools() {
        final String folder = folderName("Textures");
        restart(null);
        toggleRow(Tr.t("Dump Textures"), settings.customTextures()
                        ? Tr.t("Saves each texture the game uses to ") + folder + Tr.t("/Dump, named the way its "
                                + "replacement must be: edit one and put it in ") + folder + Tr.t(". Slows loading and fills "
                                + "storage: turn it off when done.")
                        : Tr.t("Turn Custom Textures on to choose."),
                settings.dumpTextures(), settings.customTextures(), on -> settings.setDumpTextures(on));
        final boolean dumping = settings.customTextures() && settings.dumpTextures();
        restart(null);
        toggleRow(Tr.t("Session Folders"), dumping
                        ? Tr.t("Each start of the game dumps into its own folder, ") + folder + Tr.t("/Dump/Session_<date>: "
                                + "it holds only what that session showed (one battle, for example).")
                        : Tr.t("Turn Dump Textures on to choose."),
                settings.dumpSessions(), dumping, on -> settings.setDumpSessions(on));
        toggleRow(Tr.t("Texture Creator Mode"), settings.customTextures()
                        ? Tr.t("While playing, a ticked mod is reloaded a moment after one of its files changes "
                                + "(looked at every 2 s): save a PNG and see it in the game. Turn it off when done.")
                        : Tr.t("Turn Custom Textures on to choose."),
                settings.textureCreator(), settings.customTextures(), on -> {
                    settings.setTextureCreator(on);
                    if (inGame) TextureTools.setWatch(on);
                });
        restart(null);
        toggleRow(Tr.t("Report Texture Keys"), Tr.t("Lists the name of every texture the game uses in the log (only "
                        + "the names, no pictures), so testers can check that texture packs match the game."),
                settings.textureKeyReport(), on -> settings.setTextureKeyReport(on));
    }

    /** Player-installed Vulkan drivers (GpuDrivers): choose one, install a .zip, remove one. */
    private void showGpuDrivers() {
        if (!GpuDrivers.supported()) return;
        final java.util.List<GpuDrivers.Driver> drivers = GpuDrivers.installed(activity);
        final String[] options = new String[drivers.size() + 1];
        options[0] = Tr.t("System");
        int selected = 0;
        for (int i = 0; i < drivers.size(); ++i) {
            options[i + 1] = drivers.get(i).label();
            if (drivers.get(i).id.equals(settings.gpuDriver())) selected = i + 1;
        }
        final String before = settings.gpuDriver();
        final String beforeName = options[selected];
        final String about = Tr.t("System is the phone's own driver. A driver you install (a Turnip .zip "
                + "made for Dolphin or Yuzu, for Snapdragon / Adreno) can be faster or fix broken graphics. "
                + "Mali drivers (malisx2) run on the Vulkan renderer, which starts by itself for them. "
                + "If it fails or the game closes while starting, it goes back to System by itself.");
        restart(null);
        if (openGpuDrivers != null) {
            // The launcher's GPU Driver page lists them with what is known of each (works, not tried,
            // not supported), installs and removes them.
            valueRow(Tr.t("GPU Driver"), options[selected], about, Tr.t("Manage"), true, openGpuDrivers);
            return;
        }
        choiceRow(Tr.t("GPU Driver"), about,
                options, selected, true, which -> {
                    settings.setGpuDriver(which == 0 ? "" : drivers.get(which - 1).id);
                    confirmRestart(Tr.t("GPU Driver"), options[which], beforeName,
                            () -> settings.setGpuDriver(before));
                }, false);
        // 1.2 has no launcher settings: installing and removing live here too, used from the next start.
        actionRow(Tr.t("Install GPU Driver"), Tr.t("Choose a driver .zip (it has a meta.json inside), for example "
                        + "from Download."),
                Tr.t("Install"), this::installGpuDriver);
        for (GpuDrivers.Driver driver : drivers) {
            final String what = (driver.description.isEmpty() ? "" : driver.description + " ")
                    + (driver.author.isEmpty() ? "" : Tr.t("By ") + driver.author + ".");
            actionRow(driver.label(), what.trim(), Tr.t("Remove"), () -> {
                if (driver.id.equals(settings.gpuDriver())) settings.setGpuDriver("");
                GpuDrivers.remove(activity, driver);
            });
        }
    }

    private void installGpuDriver() {
        if (!AppFiles.hasFileAccess(activity)) {
            askFileAccess(() -> android.widget.Toast.makeText(activity, Tr.t("Allow file access to choose a "
                    + "driver .zip."), android.widget.Toast.LENGTH_LONG).show());
            return;
        }
        FileBrowser.showFiles(activity, FileBrowser.downloads(), Tr.t("Choose a GPU driver"),
                Tr.t("A driver .zip with a meta.json inside (Turnip for Adreno)."),
                f -> f.getName().toLowerCase(java.util.Locale.ROOT).endsWith(".zip"),
                Tr.t("No folders or .zip files here."), file -> {
                    try {
                        final GpuDrivers.Driver driver = GpuDrivers.install(activity, file);
                        android.widget.Toast.makeText(activity, Tr.t("Installed ") + driver.label()
                                + Tr.t(". Choose it under GPU Driver."), android.widget.Toast.LENGTH_LONG).show();
                    } catch (java.io.IOException e) {
                        new Sheet(activity, Tr.t("Not a driver"), e.getMessage())
                                .action(Tr.t("OK"), null, true, false, null).show();
                    }
                    changed();
                });
    }

    private void showPerformance() {
        // Every phone; a low or mid-low one has it on from its first start.
        lowEndRow();
        choiceRow(Tr.t("Frameskip"), held("frameskip", Tr.t("The game moves one step per drawn frame, so a slow phone plays in slow "
                        + "motion. Auto skips drawing a frame when it falls behind: closer to full speed, "
                        + "choppier picture.")),
                new String[] {Tr.t("Off"), Tr.t("Auto")}, settings.frameskip() ? 1 : 0,
                !settings.fpsLock30() && free("frameskip"), which -> settings.setFrameskip(which == 1));
        toggleRow(Tr.t("30 FPS Lock"), Tr.t("Draws every other frame, evenly paced: a steady 30 FPS while the game "
                        + "and sound keep full speed. For phones that cannot hold 60. Replaces Frameskip "
                        + "while on."),
                settings.fpsLock30(), on -> settings.setFpsLock30(on));
        heldToggle("vsync", Tr.t("V-Sync"), Tr.t("Frames go out in step with the display: smoother motion."), settings.vsync(),
                on -> settings.setVSync(on));
        heldToggle("dynamic_resolution", Tr.t("Dynamic Resolution"), Tr.t("Lowers the render resolution while the GPU holds the game back "
                        + "(never below 480 lines) and raises it again when there is room. Render Resolution stays the "
                        + "highest it goes."),
                settings.dynamicResolution(), on -> settings.setDynamicResolution(on));
        toggleRow(Tr.t("Disable Fog"), Tr.t("Removes the distance haze, so far scenery stays clear. "
                        + "A small saving on slow GPUs."),
                settings.disableFog(), on -> settings.setDisableFog(on));
        toggleRow(Tr.t("Reduce Effects (Experimental)"), Tr.t("Skips glow and spark effects, such as the flashes of "
                        + "special attacks, so slow GPUs keep up in busy battles. Some effects disappear."),
                settings.reduceEffects(), on -> settings.setReduceEffects(on));
        restart(null);
        toggleRow(Tr.t("GX Thread"), Tr.t("Runs the graphics work on its own CPU core, so busy battles run faster on "
                        + "slower phones.") + (settings.gxThreadAtStart() && !settings.gxThread()
                        ? "\n" + Tr.t("On anyway while Ultra Low and the 30 FPS Lock are both on.") : ""),
                settings.gxThread(), true, on -> {
                    settings.setGxThread(on);
                    confirmRestart(Tr.t("GX Thread"), on ? "on" : "off", on ? "off" : "on",
                            () -> settings.setGxThread(!on));
                }, false);
        final boolean thermal = AppSettings.thermalSupported(activity);
        toggleRow(Tr.t("Thermal Control"), thermal
                        ? Tr.t("When the phone warms up, draws at 30 fps (the game itself keeps full speed) "
                        + "for at least a minute, and lowers the resolution if the GPU is the one working "
                        + "hard. Back to normal once it cools down.")
                        : Tr.t("Not available: needs Android 12 or newer with a thermal sensor report."),
                settings.thermalControl(), thermal, on -> settings.setThermalControl(on));
        final boolean sustained = AppSettings.sustainedSupported(activity);
        toggleRow(Tr.t("Sustained Performance"), sustained
                        ? Tr.t("Keeps the CPU and GPU at speeds the phone can hold for hours: a little slower at the "
                        + "start, but no sudden drop once it gets hot in a long session. The game no longer asks for "
                        + "the fastest cores.")
                        : Tr.t("Not available: this phone does not offer it."),
                settings.sustainedPerformance(), sustained, on -> settings.setSustainedPerformance(on));
        restart(null);
        choiceRow(Tr.t("Upload Memory"), Tr.t("Vulkan renderer: the memory the game writes its graphics data into. "
                        + "Auto measures at start which one is faster on this phone. Standard suits most phones, "
                        + "Cached helps some slow ones."),
                new String[] {Tr.t("Auto"), Tr.t("Standard"), Tr.t("Cached")}, settings.uploadMemory(), true,
                which -> settings.setUploadMemory(which));
        restart(null);
        toggleRow(Tr.t("Skip Boot"), Tr.t("Skips the logos at start, straight to the save check."), settings.skipBoot(),
                on -> settings.setSkipBoot(on));
    }

    /**
     * The Low-End preset on any phone (DeviceProfile.lowEndValues); a low or mid-low phone has it on
     * from its first start (DeviceProfile.applyOnce). Off puts back the settings from before it.
     */
    private void lowEndRow() {
        final String gpu = settings.gpuName();
        final String render = AppSettings.resolutionLabel((Float) DeviceProfile.lowEndValues(gpu, 1).get("resolution_scale"));
        final String ultraRender = AppSettings.resolutionLabel((Float) DeviceProfile.lowEndValues(gpu, 2).get("resolution_scale"));
        final String[] options = {Tr.t("Off"), Tr.t("Low-End"), Tr.t("Ultra Low")};
        choiceRow(Tr.t("Preset"), Tr.t("The lightest settings in one tap, for a phone that cannot hold "
                        + "60 fps: steadier, blurrier.") + "\n• " + Tr.t("Display Resolution") + " 480p\n• "
                        + Tr.t("Render Resolution") + " " + render + "\n• " + Tr.t("Texture Detail") + " "
                        + Tr.t("Original") + "\n• " + Tr.t("Upscaler") + " " + Tr.t("Off") + "\n• "
                        + Tr.t("Frameskip") + " " + Tr.t("Auto") + "\n• " + Tr.t("Dynamic Resolution") + " "
                        + Tr.t("On") + "\n• " + Tr.t("HD Textures") + " " + Tr.t("Off") + "\n• "
                        + Tr.t("Performance Overlay") + ": " + Tr.t("FPS") + "\n"
                        + Tr.t("Ultra Low: the same, with Display Resolution 360p, Render Resolution ") + ultraRender
                        + Tr.t(" and the 30 FPS Lock with GX Thread, for a phone that drops in the heaviest effects.") + "\n"
                        + Tr.t("Off puts back the settings from before it. Applies at once; HD Textures and "
                        + "Ultra Low's GX Thread from the next start."),
                options, settings.lowEndLevel(), true, which -> {
                    if (which == settings.lowEndLevel()) return;
                    settings.undoLowEnd();  // a switch between levels keeps the backup from before either
                    if (which > 0) settings.applyLowEnd(DeviceProfile.lowEndValues(gpu, which), which);
                    changed();
                }, false);
    }

    private void showSaveData() {
        final boolean has = SaveData.hasSave(activity);
        valueRow(Tr.t("Back Up Save"), has
                        ? android.text.format.DateFormat.getMediumDateFormat(activity)
                                        .format(new java.util.Date(SaveData.lastSaved(activity)))
                                + " " + android.text.format.DateFormat.getTimeFormat(activity)
                                        .format(new java.util.Date(SaveData.lastSaved(activity)))
                        : Tr.t("No save yet"),
                Tr.t("Back Up"), has, this::backUp);
        actionRow(Tr.t("Import Save"), Tr.t("Replaces this phone's save with a .zip made by Back Up. A running "
                        + "game is closed without saving."),
                Tr.t("Import"), this::importSave);
        final java.io.File last = SaveData.latestBackup(activity);
        valueRow(Tr.t("Undo Last Import"), last == null ? Tr.t("Nothing to undo")
                        : android.text.format.DateFormat.getMediumDateFormat(activity)
                                        .format(new java.util.Date(last.lastModified()))
                                + " " + android.text.format.DateFormat.getTimeFormat(activity)
                                        .format(new java.util.Date(last.lastModified())),
                Tr.t("Undo"), last != null, this::confirmUndoImport);
    }

    /**
     * A save import from the game: the game's process must end before its save is replaced, so the
     * start screen does it (LauncherActivity ACTION_IMPORT_SAVE) and the game opens again afterwards.
     */
    private void importFromGame(java.io.File file) {
        if (saveImport != null) {
            saveImport.run(file);
            return;
        }
        ((GameActivity) activity).toLauncher(LauncherActivity.ACTION_IMPORT_SAVE, file == null ? null : file.getPath());
    }

    private void backUp() {
        if (!AppFiles.hasFileAccess(activity)) {
            askFileAccess(() -> SaveData.startExport(activity));
            return;
        }
        final java.io.File saves = SaveData.savesDir();
        FileBrowser.showFolder(activity, saves != null ? saves : FileBrowser.downloads(),
                Tr.t("Where to save the backup"),
                Tr.t("Tap Save Here to keep it in ") + AppFiles.HOME + Tr.t("/Saves, or open another folder first."),
                folder -> SaveData.exportToFolder(activity, folder, this::changed));
    }

    private void importSave() {
        if (!AppFiles.hasFileAccess(activity)) {
            askFileAccess(() -> SaveData.startImport(activity));
            return;
        }
        FileBrowser.showFiles(activity, SaveData.importStart(), Tr.t("Choose your save backup"),
                Tr.t("The basara2heroes-save-….zip made by Back Up, or a data.bin copied from a Wii or Dolphin. "
                        + "The save on this phone is replaced (and kept for Undo Last Import)."),
                SaveData::isSaveFile, Tr.t("No folders, .zip or .bin files here."),
                this::importFromGame);
    }

    private void confirmUndoImport() {
        new Sheet(activity, Tr.t("Undo the last import?"), Tr.t("The save from before that import comes back. A "
                + "running game is closed without saving."))
                .action(Tr.t("Undo"), null, true, false, () -> importFromGame(null))
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /** Without "All files access" the folders cannot be listed: allow it, or use the phone's own picker. */
    private void askFileAccess(Runnable systemPicker) {
        new Sheet(activity, Tr.t("Allow file access"), Tr.t("To list the folders on this phone."))
                .step("1", Tr.t("Open Settings"), AppFiles.fileAccessStep())
                .step("2", Tr.t("Come back"), Tr.t("Then tap the button again."))
                .action(Tr.t("Open Settings"), null, true, false, () -> {
                    if (android.os.Build.VERSION.SDK_INT < 30) {
                        AppFiles.requestLegacyFileAccess(activity);
                        return;
                    }
                    try {
                        activity.startActivity(new android.content.Intent(
                                android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                android.net.Uri.parse("package:" + activity.getPackageName())));
                    } catch (android.content.ActivityNotFoundException e) {
                        systemPicker.run();
                    }
                })
                .action(Tr.t("Use System Picker"), Tr.t("The phone's own file picker, without the permission"), false,
                        false, systemPicker)
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /** Only opened in a build with cheats (BuildConfig.CHEATS); applied at once in the game. */
    private void showCheats() {
        note(Tr.t("Cheats change your save: back it up first (Save Data). Off in LAN play."), Sheet.WARNING_TEXT);

        final int money = settings.cheatMoney();
        final String amount = String.format(java.util.Locale.ROOT, "%,d", settings.cheatMoneyAmount());
        choiceRow(Tr.t("Money"), Tr.t("Infinite keeps the money at the amount below, whatever you buy. Once sets it "
                        + "to that amount one time (Set Now), then it goes down as you spend it."),
                new String[] {Tr.t("Off"), Tr.t("Infinite"), Tr.t("Once")}, money, true,
                which -> settings.setCheatMoney(which));
        valueRow(Tr.t("Money Amount"), amount,
                money != AppSettings.MONEY_OFF ? Tr.t("Change") : null, this::askMoneyAmount);
        if (money == AppSettings.MONEY_ONCE && !inGame && activity instanceof LauncherActivity
                && ((LauncherActivity) activity).gameProcess() == 0) {
            // No game running: a number set now would be taken as the old one when the game starts.
            valueRow(Tr.t("Set Money Now"), null, Tr.t("Start the game and load your save first, then come back "
                    + "here or use the game's menu."), Tr.t("Set Now"), false, null);
        } else if (money == AppSettings.MONEY_ONCE) {
            actionRow(Tr.t("Set Money Now"), inGame
                            ? Tr.t("With your save loaded, tap Set Now: the money becomes ") + amount + "."
                            : Tr.t("Load your save in the game first, then tap Set Now and go back "
                                    + "to the game: the money becomes ") + amount + ".",
                    Tr.t("Set Now"), () -> {
                        settings.bumpCheatMoneySeq();
                        android.widget.Toast.makeText(activity, inGame ? Tr.t("Money set.")
                                        : Tr.t("Money is set when you go back to the game."),
                                android.widget.Toast.LENGTH_SHORT).show();
                    });
        }
        toggleRow(Tr.t("Infinite HP"), Tr.t("Your characters lose no HP. Enemies and allied officers still do."),
                settings.cheatInfiniteHp(), on -> settings.setCheatInfiniteHp(on));
        toggleRow(Tr.t("Infinite Basara"), Tr.t("Your characters' Basara gauge stays full, refilled as soon as a "
                        + "Basara attack ends."),
                settings.cheatInfiniteBasara(), on -> settings.setCheatInfiniteBasara(on));
        toggleRow(Tr.t("Unlock All"), Tr.t("Opens every character, stage, skill, weapon and item. What the game "
                        + "saves stays open after you turn this off."),
                settings.cheatUnlockAll(), on -> settings.setCheatUnlockAll(on));
        geckoRows();
    }

    /** Gecko Codes (GeckoCodes, runtime/src/gecko.cpp): the switch, each code with what it can do, Add and Remove. */
    private void geckoRows() {
        group(Tr.t("Gecko Codes (Experimental)"));
        final boolean on = settings.cheatGecko();
        toggleRow(Tr.t("Gecko Codes"), Tr.t("Wii cheat codes for ") + GameInfo.ID + Tr.t(", as Dolphin runs them. "
                        + "Only codes that change the game's data work: codes that change the game's code (04 lines "
                        + "into it, C2 ASM) can't run in this port."),
                on, v -> settings.setCheatGecko(v));
        final java.util.List<GeckoCodes.Code> codes = GeckoCodes.parseIni(settings.geckoIni());
        GeckoCodes.checkAll(codes);
        if (inGame) {
            try {
                GeckoCodes.applyStates(codes, GameActivity.nativeGeckoStates());
            } catch (UnsatisfiedLinkError ignored) {
                // a libmain without Gecko codes: the check here stands
            }
        }
        for (GeckoCodes.Code code : codes) {
            toggleRow(code.name.isEmpty() ? Tr.t("(no name)") : code.name, geckoState(code), code.enabled,
                    on && code.state == 'R', v -> {
                        code.enabled = v;
                        settings.setGeckoIni(GeckoCodes.toIni(codes));
                    });
        }
        actionRow(Tr.t("Add Codes"), Tr.t("Paste a code list: each code's name on a line, then its lines "
                + "(XXXXXXXX YYYYYYYY). A Dolphin game INI works too."), Tr.t("Paste"), this::pasteGecko);
        final boolean files = AppFiles.hasFileAccess(activity);
        valueRow(Tr.t("Import File"), null, files ? geckoFiles() : Tr.t("Needs \"All files access\" for this app."),
                Tr.t("Choose"), files, this::importGecko);
        if (!codes.isEmpty()) {
            actionRow(Tr.t("Remove Codes"), null, Tr.t("Remove"), () -> removeGecko(codes));
        }
    }

    /** What Import File takes, with this game's INI name. */
    private static String geckoFiles() {
        return Tr.t("A Dolphin game INI (") + GameInfo.ID + Tr.t(".ini), a .txt code list or a .gct file.");
    }

    private static String geckoState(GeckoCodes.Code code) {
        String state;
        switch (code.state) {
            case 'R': state = Tr.t("Changes the game's data: can run here."); break;
            case 'A': state = Tr.t("Can't run in this port: ") + code.detail; break;
            case 'O': state = Tr.t("Turned off while running: ") + code.detail; break;
            default: state = Tr.t("Invalid: ") + code.detail; break;
        }
        return code.notes.isEmpty() ? state : code.notes.get(0).trim() + "\n" + state;
    }

    private void pasteGecko() {
        final android.widget.EditText input = new android.widget.EditText(activity);
        input.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE
                | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        input.setSingleLine(false);
        input.setMinLines(4);
        input.setMaxLines(8);
        input.setGravity(Gravity.TOP | Gravity.START);
        input.setTypeface(android.graphics.Typeface.MONOSPACE);
        input.setTextColor(Color.WHITE);
        input.setHintTextColor(Look.MUTED);
        input.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        input.setHint("$Name\n04XXXXXX YYYYYYYY");
        new Sheet(activity, Tr.t("Add Gecko Codes"), Tr.t("Codes for ") + GameInfo.ID + " (" + GameInfo.TITLE
                + Tr.t(", Japan). Long-press the box to paste."))
                .view(input)
                .action(Tr.t("Add"), null, true, false,
                        () -> addGecko(GeckoCodes.parseText(input.getText().toString(), Tr.t("Code"))))
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
        input.requestFocus();
    }

    private void importGecko() {
        FileBrowser.showFiles(activity, FileBrowser.downloads(), Tr.t("Choose a Gecko code file"), geckoFiles(),
                file -> {
                    final String name = file.getName().toLowerCase(java.util.Locale.ROOT);
                    return name.endsWith(".ini") || name.endsWith(".txt") || name.endsWith(".gct");
                }, Tr.t("No folders, .ini, .txt or .gct files here."), this::importGeckoFile);
    }

    private void importGeckoFile(java.io.File file) {
        final byte[] bytes;
        try {
            if (file.length() > 1 << 20) throw new java.io.IOException("larger than 1 MiB");
            bytes = java.nio.file.Files.readAllBytes(file.toPath());
        } catch (java.io.IOException e) {
            android.widget.Toast.makeText(activity, Tr.t("Could not read that file."), android.widget.Toast.LENGTH_LONG)
                    .show();
            return;
        }
        final String name = file.getName();
        final String base = name.lastIndexOf('.') > 0 ? name.substring(0, name.lastIndexOf('.')) : name;
        addGecko(name.toLowerCase(java.util.Locale.ROOT).endsWith(".gct") ? GeckoCodes.parseGct(bytes, base)
                : GeckoCodes.parseText(new String(bytes, java.nio.charset.StandardCharsets.UTF_8), base));
    }

    private void addGecko(java.util.List<GeckoCodes.Code> added) {
        if (added.isEmpty()) {
            android.widget.Toast.makeText(activity, Tr.t("No Gecko codes found there."),
                    android.widget.Toast.LENGTH_LONG).show();
            return;
        }
        GeckoCodes.checkAll(added);
        int ready = 0;
        for (GeckoCodes.Code code : added) {
            if (code.state == 'R') ++ready;
        }
        final java.util.List<GeckoCodes.Code> codes = GeckoCodes.parseIni(settings.geckoIni());
        GeckoCodes.addAll(codes, added);
        settings.setGeckoIni(GeckoCodes.toIni(codes));
        android.widget.Toast.makeText(activity, String.format(java.util.Locale.ROOT,
                Tr.t("%d codes added; %d of them can run here."), added.size(), ready),
                android.widget.Toast.LENGTH_LONG).show();
        changed();
    }

    private void removeGecko(java.util.List<GeckoCodes.Code> codes) {
        final Sheet sheet = new Sheet(activity, Tr.t("Remove Codes"), Tr.t("Tap a code to remove it."));
        for (GeckoCodes.Code code : codes) {
            sheet.action(code.name.isEmpty() ? Tr.t("(no name)") : code.name,
                    code.lines.size() + Tr.t(" lines"), false, false, () -> {
                        codes.remove(code);
                        settings.setGeckoIni(GeckoCodes.toIni(codes));
                        changed();
                    });
        }
        sheet.action(Tr.t("Remove All"), Tr.t("Every code in the list."), false, true, () -> {
            settings.setGeckoIni("");
            changed();
        });
        sheet.action(Tr.t("Cancel"), null, false, false, null);
        sheet.show();
    }

    private void askMoneyAmount() {
        final android.widget.EditText input = new android.widget.EditText(activity);
        input.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        input.setText(String.valueOf(settings.cheatMoneyAmount()));
        input.setSelectAllOnFocus(true);
        input.setTextColor(Color.WHITE);
        input.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        input.setFilters(new android.text.InputFilter[] {new android.text.InputFilter.LengthFilter(7)});
        final Runnable save = () -> {
            try {
                settings.setCheatMoneyAmount(Integer.parseInt(input.getText().toString().trim()));
            } catch (NumberFormatException ignored) {
                return;  // empty: keep the old amount
            }
            changed();
        };
        final Sheet sheet = new Sheet(activity, Tr.t("Money Amount"), Tr.t("0 to 9,999,999."))
                .view(input)
                .action(Tr.t("Save"), null, true, false, save)
                .action(Tr.t("Cancel"), null, false, false, null);
        // The keyboard can cover the Save button on a landscape phone: its Done key saves too.
        input.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        input.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId != android.view.inputmethod.EditorInfo.IME_ACTION_DONE) return false;
            save.run();
            sheet.dismiss();
            return true;
        });
        sheet.show();
        input.requestFocus();
    }

    private void showControls() {
        group(Tr.t("Gamepad"));
        actionRow(Tr.t("Gamepad Buttons"), GamepadButtons.summary(settings), Tr.t("Change"),
                () -> new GamepadButtons(activity, settings, this::changed).show());
        actionRow(Tr.t("Controller Test"), Tr.t("What Android and the game read from each connected pad, live, "
                + "with Copy for a report."), Tr.t("Open"), () -> ControllerTest.show(activity));
        choiceRow(Tr.t("Button Labels"), Tr.t("The letters the menus and Gamepad Buttons use for a pad's buttons. "
                        + "Auto reads them from the pad: a Nintendo pad selects with B, at the bottom."),
                new String[] {Tr.t("Auto"), "Xbox", "PlayStation", "Nintendo"}, settings.padLabels() + 1, true,
                which -> settings.setPadLabels(which - 1));
        choiceRow(Tr.t("Game Rumble"), Tr.t("The game's own rumble on a gamepad that can vibrate, or on a real "
                        + "Wii Remote."), new String[] {Tr.t("Off"), Tr.t("Gamepad")}, settings.rumble(), true,
                which -> settings.setRumble(which));
        toggleRow(Tr.t("Gamepad Plays Player 2"), Tr.t("The touch controls play player 1 and the first gamepad "
                        + "player 2 (a second one player 3), for the game's two-player modes on one phone. Off: the "
                        + "first gamepad plays player 1 with the touch controls and a second gamepad player 2."),
                settings.touchPlusPad(), on -> settings.setTouchPlusPad(on));
        group(Tr.t("Touch"));
        toggleRow(Tr.t("Touch Controls"), Tr.t("The on-screen Classic Controller."), settings.touchControls(),
                on -> settings.setTouchControls(on));
        // 0% is invisible controls that still work, for a memorised layout. The editor's 5% steps show as
        // the nearest step here, never as 0% unless they are 0%.
        final String[] opacities = {"0%", "20%", "40%", "60%", "80%", "100%"};
        final int opacity = opacityStep(settings);
        sliderRow(Tr.t("Touch Control Opacity"), Tr.t("How solid the controls look over the game. At 0% they are "
                        + "invisible but still work."), opacities, opacity,
                settings.touchControls(), which -> settings.setTouchOpacity(which / 5f));
        actionRow(Tr.t("Touch Control Layout"), settings.touchLayout().isEmpty()
                        ? Tr.t("Move and resize the controls while playing: Back > Edit Controls Layout.")
                        : Tr.t("Arranged by you. Change it while playing: Back > Edit Controls Layout."),
                settings.touchLayout().isEmpty() ? null : Tr.t("Reset"), () -> settings.setTouchLayout(""));
        toggleRow(Tr.t("Fixed Left Stick"), Tr.t("On: the stick moves only when touched where it is drawn. "
                        + "Off: a thumb anywhere on the empty left side grabs it."),
                settings.fixedStick(), on -> settings.setFixedStick(on));
        choiceRow(Tr.t("Swap Button"), Tr.t("Tournament played alone with a tag team: swaps to your other hero, as "
                        + "R and ZR pressed together do. Auto shows it only in those battles. Move it with Edit "
                        + "Controls Layout."), new String[] {Tr.t("Auto"), Tr.t("Always"), Tr.t("Off")},
                settings.swapButton(), settings.touchControls(), which -> settings.setSwapButton(which));
        toggleRow(Tr.t("Vibration"), Tr.t("A short buzz when a touch button is pressed."), settings.haptics(),
                on -> settings.setHaptics(on));
        toggleRow(Tr.t("Tilt"), Tr.t("Turn the phone like a steering wheel."), settings.motionTilt(),
                on -> settings.setMotionTilt(on));
        toggleRow(Tr.t("Shake"), Tr.t("Jolt the phone to shake the remote."), settings.motionShake(),
                on -> settings.setMotionShake(on));
        group(Tr.t("Camera"));
        cameraDistanceRow();
        topCameraRows();
        toggleRow(Tr.t("Keep Camera in Skills"), Tr.t("On: Camera Distance and the Top-Down Camera stay while your "
                        + "character uses a skill or special move. Off: skills show the game's own camera, as before. "
                        + "Cutscenes, stage intros and the end of a battle always use the game's camera."),
                settings.cameraKeepSkills(), settings.cameraDistance() != 0 || settings.topCamera() != 0,
                on -> settings.setCameraKeepSkills(on));
        toggleRow(Tr.t("Drag to Turn Camera"), Tr.t("Drag on the empty right side of the screen to turn the camera. The right stick is hidden while this is on."),
                settings.touchCamera(), on -> settings.setTouchCamera(on));
        // How short a drag already turns the camera; the game turns it at one speed (TouchControlsView.camAxis).
        final String[] sensitivities = {"60%", "100%", "160%", "250%"};
        sliderRow(Tr.t("Drag Camera Sensitivity"), null, sensitivities, settings.touchCameraSensitivity(),
                settings.touchCamera(), which -> settings.setTouchCameraSensitivity(which));
        toggleRow(Tr.t("Invert Camera"), Tr.t("On: the scene follows the finger (drag right, the view turns left), and the "
                        + "right touch stick is reversed both ways. Off: the game's own directions."),
                settings.invertCamera(), on -> settings.setInvertCamera(on));
    }

    /** Camera Distance, in Display and in Controls > Camera: the same row in both. */
    private void cameraDistanceRow() {
        final String[] cameraOptions = new String[AppSettings.CAMERA_DISTANCES.length];
        for (int i = 0; i < cameraOptions.length; ++i) cameraOptions[i] = AppSettings.cameraDistanceLabel(i);
        choiceRow(Tr.t("Camera Distance"), Tr.t("How far the camera stays from your character in battle. Farther shows "
                        + "more of the field. Off in LAN play. The zoom button right of + and L3 on a gamepad step "
                        + "through these too."),
                cameraOptions, settings.cameraDistance(), true, which -> settings.setCameraDistance(which));
    }

    /** Top-Down Camera: off, a level, or Custom; Angle and Distance set the view (a slider makes it Custom). */
    private void topCameraRows() {
        final int top = settings.topCamera();
        choiceRow(Tr.t("Top-Down Camera (Experimental)"), Tr.t("Battles seen from above, as in Diablo: your character "
                        + "in the middle, the view turning with the game's camera. Low, Medium and High set how steep and "
                        + "far; Angle and Distance below set your own. Cutscenes keep their own camera. Roofs, gates and "
                        + "walls between the camera and your character are cut away. Off in LAN play."),
                new String[] {Tr.t("Off"), Tr.t("Low"), Tr.t("Medium"), Tr.t("High"), Tr.t("Custom")}, top, true,
                which -> {
                    if (which < AppSettings.TOP_CAMERA_CUSTOM) settings.setTopCamera(which);
                    else settings.setTopCameraView(settings.topCameraAngle(), settings.topCameraDistance());
                });
        final int minAngle = AppSettings.TOP_CAMERA_MIN_ANGLE, angleStep = AppSettings.TOP_CAMERA_ANGLE_STEP;
        final String[] angles = new String[(AppSettings.TOP_CAMERA_MAX_ANGLE - minAngle) / angleStep + 1];
        for (int i = 0; i < angles.length; ++i) angles[i] = (minAngle + i * angleStep) + "°";
        sliderRow(Tr.t("Angle"), null, angles, (settings.topCameraAngle() - minAngle) / angleStep, top != 0,
                step -> settings.setTopCameraView(minAngle + step * angleStep, settings.topCameraDistance()));
        final int minDistance = AppSettings.TOP_CAMERA_MIN_DISTANCE;
        final String[] distances = new String[AppSettings.TOP_CAMERA_MAX_DISTANCE - minDistance + 1];
        for (int i = 0; i < distances.length; ++i) distances[i] = (minDistance + i) + " m";
        sliderRow(Tr.t("Distance"), null, distances, settings.topCameraDistance() - minDistance, top != 0,
                step -> settings.setTopCameraView(settings.topCameraAngle(), minDistance + step));
    }

    /** RAM under 4.5 GB, or a render scale below 1x: HD Textures costs a lot and shows little. */
    private boolean weakPhone() {
        final android.app.ActivityManager am = activity.getSystemService(android.app.ActivityManager.class);
        final android.app.ActivityManager.MemoryInfo info = new android.app.ActivityManager.MemoryInfo();
        if (am != null) am.getMemoryInfo(info);
        final float scale = settings.resolutionScale();
        return (info.totalMem > 0 && info.totalMem < (4500L << 20)) || (scale > 0f && scale < 1f);
    }

    private static String folderName(String sub) {
        return AppFiles.HOME + "/" + sub;
    }

    private void confirmClearHdCache() {
        new Sheet(activity, Tr.t("Clear HD Texture Cache?"), Tr.t("The sharper textures are made again while you play."))
                .action(Tr.t("Clear"), null, true, true, () -> {
                    final java.io.File dir = AppFiles.hdCacheDir();
                    if (dir != null) hdCacheWork(dir, true);
                    changed();
                })
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /** "WxH" the game renders at for the chosen scale (0: the screen's own size). */
    static String renderSize(Activity activity, AppSettings settings) {
        final float scale = settings.resolutionScale();
        final DisplayMetrics m = screenMetrics(activity);
        final int screenLong = Math.max(m.widthPixels, m.heightPixels), screenShort = Math.min(m.widthPixels, m.heightPixels);
        final int h = outputLines(activity, settings);
        final int w = screenShort > 0 ? Math.round(screenLong * (float) h / screenShort) : screenLong;
        if (scale <= 0f) return w + "×" + h;
        final float aspect;
        switch (settings.aspectMode()) {
            case AppSettings.ASPECT_4_3: aspect = 4f / 3f; break;
            case AppSettings.ASPECT_16_9: aspect = 16f / 9f; break;
            default: aspect = h > 0 ? Math.max((float) w / h, 16f / 9f) : 16f / 9f; break;
        }
        final int lines = Math.round(480 * scale);
        return Math.round(lines * aspect) + "×" + lines;
    }

    // --- rows ------------------------------------------------------------------------------------
    // Rows in the launcher's look: the name, the description, and the control (a switch, a row of
    // choices, − track +, ‹ value › or a small button), every one 48 dp to touch and reachable with a
    // gamepad. One builder for both (row): the control goes beside the name when it fits, beneath when not.

    interface Toggle { void set(boolean on); }
    interface Choice { void pick(int which); }

    /** The next row is only read at start: its name gets a RESTART tag. */
    private boolean pendingRestart;

    /** Marks the next row as applying at the next start (`text` is not shown any more). */
    void restart(String text) {
        pendingRestart = true;
    }

    /** A heading and a wrapped line of text, for the rows an owner fills (Save State). */
    void heading(String title) { group(title); }
    void noteRow(String text, int color) { note(text, color); }

    /** A dim heading and a line between groups in one section. */
    private void group(String title) {
        final TextView caption = Look.label(activity, title);
        caption.setPadding(dp(8), dp(18), dp(8), dp(6));
        rows.addView(caption, Ui.matchWidth(0));
        rows.addView(Look.rule(activity, Look.BORDER));
    }

    /** A wrapped line of text between rows: status lines and warnings. */
    private void note(String text, int color) {
        final TextView view = Look.text(activity, text, 13, tone(color));
        view.setPadding(dp(8), dp(6), dp(8), dp(6));
        rows.addView(view, Ui.matchWidth(0));
    }

    /** Ui's colours for notes, in the launcher's palette. */
    private static int tone(int color) {
        if (color == Ui.WARNING || color == Sheet.WARNING_TEXT) return Look.ERROR;
        if (color == Ui.SUCCESS) return Look.OK;
        if (color == Ui.MUTED) return Look.MUTED;
        if (color == Ui.SECONDARY) return Look.TEXT2;
        return Look.WASHI;
    }

    /** The switch showing `on`; the row takes the tap. */
    private View toggleMark(boolean on) {
        return new Look.Switch(activity, on);
    }

    /** Values of the restart-only rows when this game started (the process lives as long as the game). */
    private static final java.util.Map<String, String> START_VALUES = new java.util.HashMap<>();
    private static final java.util.Map<String, String> PENDING = new java.util.LinkedHashMap<>();

    /** Restart-only settings changed since the game started: name → "before → now". */
    static java.util.Map<String, String> pendingRestarts() {
        return java.util.Collections.unmodifiableMap(PENDING);
    }

    /** The value the next card shows, for the restart tracking (null: not tracked). */
    private String rowValue;

    /** A row with `control` beside the name when it fits, beneath it when not (Beside). */
    LinearLayout card(String title, String about, View control, boolean underneath, boolean enabled) {
        if (control != null && underneath && described) {
            // The launcher's portrait page: choices across the row beneath, so the description keeps the width.
            control.setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT));
        }
        return row(title, null, about, null, control, enabled);
    }

    /** A description longer than this many characters may be cut on a phone's line: it gets a "?" too. */
    private static final int ONE_LINE = 48;

    /** A game row waiting for Restart: the mockup's gold at 8%. */
    private static final int WAITING_TINT = 0x14D4A84B;

    /** The last row, so the next one gets a line between them (none after a heading or a note). */
    private View lastCard;

    /**
     * Every settings row, on the launcher and in the game (docs-ui/DESIGN.md): the name (with a RESTART tag
     * when the setting is read at start), `trailing` (a slider's value) and a "?" on its right; `value`
     * under it in the lighter grey; then the description's first sentence on one line (the "?" or a gamepad
     * on the row opens the rest); `control` beside all that when it fits, across the row beneath when not
     * (Beside). In the game a setting read only at start that differs from the value the game started with
     * fills its tag in gold, tints the row and is counted (pendingRestarts) until it is set back or the game
     * restarts. Quick Settings' rows are shorter.
     */
    private LinearLayout row(String title, String value, String about, View trailing, View control,
                             boolean enabled) {
        boolean waiting = false;
        if (!described && pendingRestart && rowValue != null) {
            final String before = START_VALUES.computeIfAbsent(title, k -> rowValue);
            waiting = !before.equals(rowValue);
            if (waiting) PENDING.put(title, before + " → " + rowValue);
            else PENDING.remove(title);
        }
        final android.text.SpannableStringBuilder name = new android.text.SpannableStringBuilder(title);
        if (pendingRestart) {
            name.append("  ");
            final int start = name.length();
            name.append(Tr.t("Restart").toUpperCase(java.util.Locale.ROOT));
            name.setSpan(new BadgeSpan(activity, waiting), start, name.length(),
                    android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        pendingRestart = false;
        rowValue = null;
        // Held by the Low-End preset: the reason gets a gold line of its own, never cut with the description.
        final boolean held = about != null && about.endsWith(heldNote());
        if (held) about = about.substring(0, about.length() - heldNote().length()).trim();
        final String full = about == null ? "" : about.trim();
        final String summary = Look.firstSentence(full);
        final boolean more = !full.isEmpty() && (!summary.equals(full) || summary.length() > ONE_LINE);

        final LinearLayout words = new LinearLayout(activity);
        words.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout top = new LinearLayout(activity);
        top.setGravity(Gravity.CENTER_VERTICAL);
        top.addView(Look.bold(activity, name, described ? 15 : 14, Look.WASHI),
                new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        if (trailing != null) {
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            params.leftMargin = dp(12);
            top.addView(trailing, params);
        }
        Help help = null;
        if (!full.isEmpty()) {
            final TextView line = Look.text(activity, summary, 12, Look.MUTED);
            line.setEllipsize(android.text.TextUtils.TruncateAt.END);
            line.setPadding(0, dp(2), 0, 0);
            help = new Help(title, summary, full, line);
        }
        TextView helpView = null;
        if (more) {
            final Help h = help;
            final TextView mark = Look.helpMark(activity, opened.contains(title), null);
            helpView = mark;
            mark.setOnClickListener(v -> {
                final boolean now = !opened.remove(h.key);
                if (now) opened.add(h.key);
                showHelp(h, now);
                Look.setHelpMark(mark, now);
            });
            // Laid out no taller than the name, so the row stays compact; the row hands it a full 48 dp
            // square of touches round the ring (below), so a near miss opens the text, never flips the switch.
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            params.topMargin = -dp(10);
            params.bottomMargin = -dp(10);
            params.rightMargin = -dp(8);
            top.addView(mark, params);
        }
        words.addView(top, Ui.matchWidth(0));
        if (held) {
            final TextView reason = Look.text(activity, heldNote(), 12, Look.GOLD_LIGHT);
            reason.setPadding(0, dp(2), 0, 0);
            words.addView(reason);
        }
        if (value != null && !value.isEmpty()) {
            final TextView shown = Look.text(activity, value, 13, Look.TEXT2);
            shown.setMaxLines(3);
            shown.setEllipsize(android.text.TextUtils.TruncateAt.END);
            shown.setPadding(0, dp(2), 0, 0);
            words.addView(shown);
        }
        if (help != null) {
            words.addView(help.line);
            showHelp(help, opened.contains(title));
        }
        final Beside body = new Beside(activity, dp(16));
        body.addView(words);
        if (control != null) body.addView(control);

        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        // Quick Settings sits beside the pause screen's actions: five rows fit a 360 dp tall phone.
        final boolean quickRow = section == QUICK;
        final int pad = dp(quickRow ? 2 : described ? 10 : 6);
        row.setPadding(dp(8), pad, dp(8), pad);
        row.setMinimumHeight(dp(quickRow ? Look.TOUCH : 56));
        row.addView(body, Ui.matchWidth(0));
        if (waiting) row.setBackgroundColor(WAITING_TINT);
        row.setTag(help);  // describe() opens it while a gamepad is on the row
        if (helpView != null) {
            final TextView mark = helpView;
            row.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
                final android.graphics.Rect hit = new android.graphics.Rect();
                mark.getDrawingRect(hit);
                row.offsetDescendantRectToMyCoords(mark, hit);
                final int half = dp(Look.TOUCH) / 2;
                hit.set(hit.centerX() - half, hit.centerY() - half, hit.centerX() + half, hit.centerY() + half);
                row.setTouchDelegate(new android.view.TouchDelegate(hit, mark));
            });
        }
        if (!enabled) row.setAlpha(0.4f);
        if (lastCard != null && rows.getChildCount() > 0 && rows.getChildAt(rows.getChildCount() - 1) == lastCard) {
            final View rule = Look.rule(activity, Look.RULE);
            final LinearLayout.LayoutParams ruleParams = (LinearLayout.LayoutParams) rule.getLayoutParams();
            ruleParams.leftMargin = dp(8);
            ruleParams.rightMargin = dp(8);
            rows.addView(rule, ruleParams);
        }
        rows.addView(row, Ui.matchWidth(0));
        lastCard = row;
        return row;
    }

    /**
     * A game row's body: the words, and the control on their right when it needs at most three fifths of
     * the row, else across the row beneath them (a long row of choices wraps there). A control laid out
     * MATCH_PARENT (a slider) always goes beneath; one with a fixed size (the switch) keeps it.
     */
    private static final class Beside extends android.view.ViewGroup {
        private final int gap;
        private boolean under;

        Beside(android.content.Context context, int gap) {
            super(context);
            this.gap = gap;
        }

        private static int spec(int size, int mode) {
            return MeasureSpec.makeMeasureSpec(size, mode);
        }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            final int width = MeasureSpec.getSize(widthSpec);
            final View words = getChildAt(0);
            final View control = getChildCount() > 1 ? getChildAt(1) : null;
            int controlWidth = 0;
            under = false;
            if (control != null) {
                final LayoutParams own = control.getLayoutParams();
                final int height = own != null && own.height > 0 ? spec(own.height, MeasureSpec.EXACTLY)
                        : spec(0, MeasureSpec.UNSPECIFIED);
                if (own != null && own.width == LayoutParams.MATCH_PARENT) {
                    under = true;
                } else {
                    // Its natural width: a row of choices on one line, a button its label's.
                    control.measure(own != null && own.width > 0 ? spec(own.width, MeasureSpec.EXACTLY)
                            : spec(0, MeasureSpec.UNSPECIFIED), height);
                    controlWidth = control.getMeasuredWidth();
                    under = controlWidth > width * 3 / 5;
                }
                if (under) control.measure(spec(width, MeasureSpec.EXACTLY), height);
            }
            final int wordsWidth = under || control == null ? width : Math.max(0, width - controlWidth - gap);
            words.measure(spec(wordsWidth, MeasureSpec.EXACTLY), spec(0, MeasureSpec.UNSPECIFIED));
            int height = words.getMeasuredHeight();
            if (control != null) {
                height = under ? height + gap / 2 + control.getMeasuredHeight()
                        : Math.max(height, control.getMeasuredHeight());
            }
            setMeasuredDimension(width, resolveSize(height, heightSpec));
        }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b) {
            final View words = getChildAt(0);
            final View control = getChildCount() > 1 ? getChildAt(1) : null;
            if (control == null || under) {
                words.layout(0, 0, words.getMeasuredWidth(), words.getMeasuredHeight());
                if (control != null) {
                    final int top = words.getMeasuredHeight() + gap / 2;
                    control.layout(0, top, control.getMeasuredWidth(), top + control.getMeasuredHeight());
                }
                return;
            }
            final int height = b - t, width = r - l;
            final int wordsTop = (height - words.getMeasuredHeight()) / 2;
            words.layout(0, wordsTop, words.getMeasuredWidth(), wordsTop + words.getMeasuredHeight());
            final int controlTop = (height - control.getMeasuredHeight()) / 2;
            control.layout(width - control.getMeasuredWidth(), controlTop, width,
                    controlTop + control.getMeasuredHeight());
        }
    }

    /**
     * The RESTART tag inside a row's name, so it follows the last word when the name wraps: a gold edge,
     * or `filled` in gold once the change waits for Restart (the game's rows).
     */
    private static final class BadgeSpan extends android.text.style.ReplacementSpan {
        private final android.graphics.Paint paint = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        private final float pad, edge;
        private final boolean filled;

        BadgeSpan(Activity activity, boolean filled) {
            this.filled = filled;
            paint.setTypeface(Look.bold(activity));
            paint.setTextSize(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 10,
                    activity.getResources().getDisplayMetrics()));
            paint.setLetterSpacing(0.04f);
            pad = Look.dp(activity, 6);
            edge = Math.max(1, Look.dp(activity, 1));
        }

        @Override
        public int getSize(android.graphics.Paint p, CharSequence text, int start, int end,
                           android.graphics.Paint.FontMetricsInt fm) {
            return Math.round(paint.measureText(text, start, end) + 2 * pad);
        }

        @Override
        public void draw(android.graphics.Canvas canvas, CharSequence text, int start, int end, float x, int top,
                         int y, int bottom, android.graphics.Paint p) {
            final android.graphics.Paint.FontMetrics m = paint.getFontMetrics();
            final float h = (m.descent - m.ascent) + edge * 4;
            final float mid = y + (p.ascent() + p.descent()) / 2;
            final float w = paint.measureText(text, start, end) + 2 * pad;
            paint.setStyle(filled ? android.graphics.Paint.Style.FILL : android.graphics.Paint.Style.STROKE);
            paint.setStrokeWidth(edge);
            paint.setColor(Look.GOLD);
            canvas.drawRect(x + edge / 2, mid - h / 2, x + w - edge / 2, mid + h / 2, paint);
            paint.setStyle(android.graphics.Paint.Style.FILL);
            paint.setColor(filled ? 0xFF1B1300 : Look.GOLD_LIGHT);
            canvas.drawText(text, start, end, x + pad, mid - (m.ascent + m.descent) / 2, paint);
        }
    }

    /** The whole row toggles; the switch on the right shows it. */
    void toggleRow(String title, String about, boolean on, Toggle toggle) {
        toggleRow(title, about, on, true, toggle);
    }

    /** Disabled: dimmed, off, and does nothing when tapped (the phone cannot do it). */
    void toggleRow(String title, String about, boolean on, boolean enabled, Toggle toggle) {
        toggleRow(title, about, on, enabled, toggle, true);
    }

    private void toggleRow(String title, String about, boolean on, boolean enabled, Toggle toggle, boolean redraw) {
        on = on && enabled;
        rowValue = on ? Tr.t("On") : Tr.t("Off");
        final LinearLayout row = card(title, about, toggleMark(on), false, enabled);
        if (!enabled) return;
        final boolean was = on;
        final View.OnClickListener flip = v -> {
            toggle.set(!was);
            if (redraw) changed();
        };
        // The ripple keeps the gold tint of a game row that waits for Restart.
        final int tint = row.getBackground() instanceof android.graphics.drawable.ColorDrawable
                ? ((android.graphics.drawable.ColorDrawable) row.getBackground()).getColor() : Color.TRANSPARENT;
        row.setBackground(Look.touch(activity, tint, 0));
        row.setContentDescription(title + ", " + (was ? Tr.t("On") : Tr.t("Off")));
        Look.focusable(row, flip);
    }

    /** Every option in view as a row of choices, the chosen one in crimson. */
    void choiceRow(String title, String about, String[] options, int selected, boolean enabled, Choice choice) {
        choiceRow(title, about, options, selected, enabled, choice, true);
    }

    /** `redraw` false: `choice` saves and redraws by itself (it may ask first). */
    private void choiceRow(String title, String about, String[] options, int selected, boolean enabled,
                           Choice choice, boolean redraw) {
        final Ui.FlowLayout choices = new Ui.FlowLayout(activity, dp(6));
        for (int i = 0; i < options.length; ++i) {
            final int which = i;
            choices.addView(Look.segment(activity, options[i], i == selected, enabled, v -> {
                if (which == selected) return;
                choice.pick(which);
                if (redraw) changed();
            }));
        }
        rowValue = options[Math.max(0, Math.min(selected, options.length - 1))];
        card(title, about, choices, true, enabled);
    }

    /**
     * Quick Settings' ‹ value › (Pause.dc.html): the arrows step through the options, and so do left and
     * right on a gamepad while it is on the value (at either end the key moves the focus on instead); A
     * steps on, from the last back to the first.
     */
    private void stepperRow(String title, String[] options, int selected, boolean enabled, Choice choice) {
        final LinearLayout control = new LinearLayout(activity);
        control.setGravity(Gravity.CENTER_VERTICAL);
        // Posted like a click: the change draws the rows again, which must not happen inside the touch or
        // key event that asked for it (see Look.Track).
        final java.util.function.IntConsumer pick = next -> control.post(() -> {
            choice.pick(next);
            changed();
        });
        for (int side = -1; side <= 1; side += 2) {
            final int next = selected + side;
            final boolean can = enabled && next >= 0 && next < options.length;
            final android.widget.FrameLayout arrow = new android.widget.FrameLayout(activity);
            arrow.setBackground(Look.touchInset(activity, Look.PANEL_HI, Look.BORDER, 6));
            arrow.addView(new Look.Glyph(activity, side < 0 ? Look.Glyph.BACK : Look.Glyph.FORWARD, Look.TEXT2, 2.5f),
                    new android.widget.FrameLayout.LayoutParams(dp(14), dp(14), Gravity.CENTER));
            arrow.setContentDescription(side < 0 ? Tr.t("Less") : Tr.t("More"));
            // Touch only: a gamepad steps with left and right on the value.
            if (can) arrow.setOnClickListener(v -> pick.accept(next));
            else arrow.setAlpha(0.4f);
            if (side > 0) {
                final TextView value = Look.bold(activity, options[selected], 14, Look.GOLD_LIGHT);
                value.setGravity(Gravity.CENTER);
                value.setSingleLine(true);
                value.setMinWidth(dp(104));
                value.setPadding(dp(6), 0, dp(6), 0);
                control.addView(value, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                        dp(Look.TOUCH)));
            }
            control.addView(arrow, new LinearLayout.LayoutParams(dp(Look.TOUCH), dp(Look.TOUCH)));
        }
        if (enabled) {
            control.setContentDescription(title + ", " + options[selected]);
            Look.focusable(control, v -> pick.accept((selected + 1) % options.length));
            control.setOnKeyListener((v, keyCode, event) -> {
                if (keyCode != android.view.KeyEvent.KEYCODE_DPAD_LEFT && keyCode != android.view.KeyEvent.KEYCODE_DPAD_RIGHT) {
                    return false;
                }
                final int next = selected + (keyCode == android.view.KeyEvent.KEYCODE_DPAD_LEFT ? -1 : 1);
                if (next < 0 || next >= options.length) return false;
                if (event.getAction() == android.view.KeyEvent.ACTION_DOWN) pick.accept(next);
                return true;
            });
        }
        rowValue = options[selected];
        card(title, null, control, false, enabled);
    }

    /** − track +, the value in gold beside the name (the mockups' volume rows): saved when let go. */
    private void sliderRow(String title, String about, String[] options, int selected, boolean enabled, Choice choice) {
        final TextView shown = Look.bold(activity, options[selected], described ? 15 : 14, Look.GOLD_LIGHT);
        final Look.Track track = new Look.Track(activity, options.length - 1, selected);
        track.setContentDescription(title);
        track.setListener(new Look.Track.Listener() {
            @Override
            public void moving(int step) {
                shown.setText(options[step]);
            }

            @Override
            public void released(int step) {
                if (step == selected) return;
                choice.pick(step);
                SettingsMenu.this.changed();
            }
        });
        rowValue = options[selected];
        final LinearLayout stepper = Look.stepper(activity, track, enabled);
        // Across the row beneath the name and its value, as the mockup's volume row.
        stepper.setLayoutParams(new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        row(title, null, about, shown, stepper, enabled);
    }

    /** Buttons that each turn on or off by themselves; the lit ones are on. */
    private void multiRow(String title, String about, String[] options, boolean[] lit, boolean enabled,
                          Choice flip) {
        final Ui.FlowLayout chips = new Ui.FlowLayout(activity, dp(6));
        for (int i = 0; i < options.length; ++i) {
            final int which = i;
            final View.OnClickListener click = v -> {
                flip.pick(which);
                changed();
            };
            chips.addView(Look.segment(activity, (lit[i] ? "✓ " : "") + options[i], lit[i], enabled, click));
        }
        final StringBuilder value = new StringBuilder();
        for (int i = 0; i < options.length; ++i) {
            if (lit[i]) value.append(value.length() > 0 ? ", " : "").append(options[i]);
        }
        rowValue = value.length() > 0 ? value.toString() : Tr.t("Off");
        card(title, about, chips, true, enabled);
    }

    /** A small button beside the name (none when `label` is null: nothing to do now). */
    void actionRow(String title, String about, String label, Runnable action) {
        valueRow(title, null, about, label, label != null, action);
    }

    /** `value` under the name (the amount, the version, the cache size), the button beside it. */
    void valueRow(String title, String value, String label, Runnable action) {
        valueRow(title, value, null, label, label != null, action);
    }

    /** `enabled` false: the button is shown dimmed with its name, and does nothing. */
    void valueRow(String title, String value, String label, boolean enabled, Runnable action) {
        valueRow(title, value, null, label, enabled, action);
    }

    /** As above, with the description under the value. */
    void valueRow(String title, String value, String about, String label, boolean enabled, Runnable action) {
        final TextView button = label == null ? null
                : Look.small(activity, label, enabled ? Look.GOLD_LIGHT : Look.MUTED, enabled ? Look.GOLD : Look.BORDER,
                        enabled ? v -> {
                            action.run();
                            changed();
                        } : null);
        if (button != null && !enabled) {
            button.setAlpha(0.5f);
            button.setFocusable(false);
            button.setClickable(false);
        }
        row(title, value, about, null, button, true);
    }

    /** A button of buttonsRow: gold (the row's main ones), plain, or red (one that removes something). */
    static final int BUTTON_GOLD = 0, BUTTON_PLAIN = 1, BUTTON_DANGER = 2;

    /**
     * `value` under the name and small buttons in the order given, beside them while they fit and wrapped
     * beneath when not (the save state slots: Save, Load, Delete, Rename). A null action leaves its button
     * dimmed and out of a gamepad's way; each action redraws the rows itself when it changes something.
     */
    void buttonsRow(String title, String value, String[] labels, int[] kinds, Runnable[] actions) {
        final Ui.FlowLayout buttons = new Ui.FlowLayout(activity, dp(6));
        for (int i = 0; i < labels.length; ++i) {
            final Runnable action = actions[i];
            final boolean enabled = action != null;
            final int kind = kinds[i];
            final int text = !enabled ? Look.MUTED
                    : kind == BUTTON_DANGER ? Look.ERROR : kind == BUTTON_GOLD ? Look.GOLD_LIGHT : Look.TEXT2;
            final int edge = !enabled ? Look.BORDER
                    : kind == BUTTON_DANGER ? Look.ERROR_EDGE : kind == BUTTON_GOLD ? Look.GOLD : Look.BORDER;
            final TextView button = Look.small(activity, labels[i], text, edge, enabled ? v -> action.run() : null);
            // After small()'s background, whose inset took the sides' padding: room around a longer label
            // ("Ganti Nama"), and four buttons still fit beside the name on a phone.
            button.setPadding(dp(10), 0, dp(10), 0);
            button.setMinWidth(dp(52));
            button.setContentDescription(labels[i] + ", " + title);
            if (!enabled) {
                button.setAlpha(0.5f);
                button.setFocusable(false);
                button.setClickable(false);
            }
            buttons.addView(button);
        }
        row(title, value, null, null, buttons, true);
    }

    private int dp(int value) {
        return Ui.dp(activity, value);
    }
}
