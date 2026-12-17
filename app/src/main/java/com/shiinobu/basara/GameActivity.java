package com.shiinobu.basara;

import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.os.Process;
import android.system.Os;
import android.util.Log;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLControllerManager;

/**
 * The game: SDL's activity running libmain.so (the translated game, its runtime, SDL and Dawn,
 * linked into one library), with the on-screen remote and the phone's motion on top.
 */
public final class GameActivity extends SDLActivity
        implements TouchControlsView.Listener, MotionInput.Listener {
    private static final String TAG = "Basara";

    /** Player 1's on-screen remote and motion (runtime/src/android/android_bridge.cpp). */
    static native void nativeSetTouchState(int buttons, boolean shake, float tilt);
    static native void nativeSetTouchSticks(float leftX, float leftY, float rightX, float rightY);

    /** The Display menu: aspect, render scale (480 lines per 1x), FPS counter (DisplaySettings). */
    static native void nativeApplyDisplaySettings(int aspect, float renderScale, boolean showFps,
            boolean dynamicResolution, int overlayItems, boolean frameGraph, boolean thermalControl,
            int textureFilter);

    /** Settings > Cheats (runtime/src/cheats.cpp); a new onceSeq sets the money once at the next frame. */
    static native void nativeApplyCheats(int money, int amount, int onceSeq, boolean infiniteHp,
            boolean infiniteBasara, boolean unlockAll);
    /**
     * Settings > Cheats > Gecko Codes (runtime/src/gecko.cpp): the codes as a Dolphin game INI, run when `on`.
     * Returns each code's state, one "state TAB detail" line per code (GeckoCodes.applyStates).
     */
    static native String nativeSetGeckoCodes(boolean on, String ini);
    /** The codes' states now: O for a code the game turned off while it ran. */
    static native String nativeGeckoStates();

    /** Settings > Controls > Camera > Camera Distance, the zoom button and L3 (1 = the game's camera). */
    static native void nativeSetCameraDistance(float distance);
    /** Settings > Controls > Camera > Top-Down Camera: degrees above the horizon and metres; either 0 is off. */
    static native void nativeSetTopCameraView(int angle, int metres);
    /** Settings > Controls > Camera > Keep Camera in Skills: both cameras above stay through a hero's skill shots. */
    static native void nativeSetCameraKeepSkills(boolean on);
    static native void nativeSetDisableFog(boolean disabled);
    static native void nativeSetReduceEffects(boolean on);

    /** Settings > Controls > Gamepad Buttons (GamepadButtons): "a=b,b=a,...", "" = the default layout. */
    static native void nativeSetGamepadMap(String map);
    /** Settings > Controls > Game Rumble (AppSettings.rumble): 0 off, 1 the game's rumble on the gamepad. */
    static native void nativeSetRumble(int mode);
    /** Settings > Controls > Gamepad Plays Player 2 (AppSettings.touchPlusPad). */
    static native void nativeSetTouchPlusPad(boolean on);
    /** Settings > Controls > Controller Test: what SDL made of each pad, one line each ("" before SDL is up). */
    static native String nativeGamepadReport();

    /** The in-game settings: upscaler (0 off, 1 FSR Light, 2 FSR Full, 3 SGSR), frameskip (0 off, 1 auto, 2 30 FPS lock). */
    static native void nativeApplyLiveSettings(int upscaler, int frameskip);
    /** Sustained Performance while playing: the CPU boost lets go (true) or comes back (cpu_boost.cpp). */
    static native void nativeSetSustained(boolean on);
    /** VSync while playing, from the next present. */
    static native void nativeSetVSync(boolean on);

    /** "GPU name\n1|0":the GPU the game draws with and whether its compatibility fixes are on. */
    static native String nativeGraphicsInfo();

    /** What this phone is called in LAN room lists (netplay). */
    static native void nativeSetDeviceName(String name);

    /** Whether this run is a LAN session, and leaving one (the host keeps the session's save). */
    static native boolean nativeSessionActive();
    static native void nativePrepareToLeave();
    /** A tap on the game's menus, as fractions of the screen. */
    static native void nativeTap(float x, float y);
    static native void nativePointer(float x, float y, boolean held);
    /** Whether a menu that taps drive is up (the remote is hidden then). */
    static native boolean nativeTapScreen();
    /** Whether the game is set for a one-player Tournament tag team (the touch Swap button shows then). */
    static native boolean nativeTagBattle();
    /** {render scale, show FPS, aspect} after the game's own settings window changed them, else null. */
    static native float[] nativeTakeSettings();
    /**
     * The app left the screen (true) or came back (false). Leaving, the game writes a backup Quick Save
     * of the progress so far (deleted again when the app comes back) and pauses; nativeGamePaused says
     * when it has (runtime/src/host_suspend.h).
     */
    static native void nativeSetBackground(boolean background);
    static native boolean nativeGamePaused();
    /** The overlay's battery: many phones deny the power_supply files to apps, so it comes from here. */
    static native void nativeSetBattery(int percent, float tempC);
    /** The Back menu: pause the game while it is open (true), carry on (false). */
    static native void nativeSetMenuPause(boolean paused);
    /** Save states (experimental): op 1 save, 2 load, slot 1-3; false while another one runs (or LAN, or off). */
    static native boolean nativeStateRequest(int op, int slot);
    /** "" while one runs, then "saved|slot|size|time", "loaded|slot|scene|time", "fail|slot|why"... once. */
    static native String nativeStateResult();

    /** How long leaving the app waits for the backup save and the pause, before SDL's own pause. */
    private static final long SUSPEND_WAIT_MS = 1500;

    private WifiManager.MulticastLock multicastLock;

    private AppSettings settings;
    private TouchControlsView touch;
    private MotionInput motion;
    private boolean nativeReady;
    private int touchButtons;
    private boolean motionShake;
    private float motionTilt;

    /**
     * Display Resolution: the game draws into a surface of that many lines and the compositor stretches
     * it to the screen for free (ARMSX2's hardware scaler), so the swapchain and every full-screen pass
     * (presentation, snapshot, overlay) cost less GPU time. Nothing when it is at or above the screen.
     */
    /** The Display Resolution in use (0: the screen's own), so a change while playing resizes once. */
    private int appliedLines = -1;

    /**
     * Display Resolution: the surface's own size, below the screen's. Changed while playing, the
     * surface is resized and the renderer makes its swapchain again, as after a rotation.
     */
    private void applyDisplayResolution() {
        if (mSurface == null) return;
        int lines = settings.displayLines();
        final android.util.DisplayMetrics m = new android.util.DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(m);
        final int longSide = Math.max(m.widthPixels, m.heightPixels), shortSide = Math.min(m.widthPixels, m.heightPixels);
        if (shortSide <= 0 || lines >= shortSide * 0.95f) lines = 0;
        if (lines == appliedLines) return;
        final boolean first = appliedLines < 0;
        appliedLines = lines;
        if (lines <= 0) {
            if (!first) mSurface.getHolder().setSizeFromLayout();  // the screen's own size again
            if (!first) Log.i(TAG, "display resolution: the screen's own");
            return;
        }
        final int width = Math.round(longSide * (float) lines / shortSide) & ~1;
        mSurface.getHolder().setFixedSize(width, lines);  // the game is landscape (sensorLandscape)
        Log.i(TAG, "display resolution: " + width + "x" + lines + " on a " + longSide + "x" + shortSide + " screen");
    }

    /**
     * Always landscape, either way up by the sensor, whether or not auto-rotate is on. SDL would ask
     * for USER_LANDSCAPE, which stays on one side while the player has rotation locked.
     */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    private static void notePrepareError(StringBuilder errors, String step, Exception e) {
        Log.e(TAG, "could not prepare the game's files (" + step + ")", e);
        errors.append(step).append(": ").append(e).append('\n')
                .append(Log.getStackTraceString(e)).append('\n');
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        CrashReport.installJavaHandler(this);
        CrashReport.testCrashIfAsked();
        settings = new AppSettings(this);
        Tr.init(this);  // the in-game menu speaks the launcher's language
        // Each step on its own: one failing (a full disk while the runtime files are copied after an
        // update) used to skip Config.toml and the env below, and the game then stopped at once with
        // "No DVD root is configured". The failures go to the run's log folder for tester reports.
        final StringBuilder prepareErrors = new StringBuilder();
        java.io.File runLogs = null;
        try {
            runLogs = AppFiles.newRunLogDir();
        } catch (Exception e) {
            notePrepareError(prepareErrors, "newRunLogDir", e);
        }
        final java.io.File logs = runLogs;
        try {
            AppFiles.prepareRuntime(this);
        } catch (Exception e) {
            notePrepareError(prepareErrors, "prepareRuntime", e);
        }
        try {
            final String driverOff = GpuDrivers.checkLastStart(this, settings);
            if (driverOff != null) Toast.makeText(this, driverOff, Toast.LENGTH_LONG).show();
            GpuDrivers.applyToGame(this, settings);
        } catch (Exception e) {
            notePrepareError(prepareErrors, "gpu drivers", e);
        }
        // The mods' layer is made by the launcher before it opens the game; a start that came another way (back from
        // the recent apps after the process was ended) makes a small one here, or starts without mods this once.
        try {
            prepareMods();
        } catch (Exception | Error e) {
            notePrepareError(prepareErrors, "mods", new Exception(e));
        }
        try {
            AppFiles.writeConfig(this, settings);
        } catch (Exception e) {
            notePrepareError(prepareErrors, "writeConfig", e);
        }
        // Saves: back after a new install or Clear data (from Basara2Heroes/Saves/Auto), and the last
        // session's save copied out, before the game opens its NAND.
        if (SaveData.autoRestore(this)) {
            Toast.makeText(this, Tr.t("Your save was restored from Basara2Heroes/Saves/Auto."), Toast.LENGTH_LONG).show();
        }
        SaveData.autoBackup(this);
        try {
            DevTools.onGameStart(this);  // before the runtime reads env.txt
        } catch (Exception e) {
            notePrepareError(prepareErrors, "DevTools", e);
        }
        if (prepareErrors.length() > 0) {
            Toast.makeText(this, "Could not prepare the game's files: " + prepareErrors.toString().split("\n", 2)[0],
                    Toast.LENGTH_LONG).show();
            if (logs != null) {
                try (java.io.FileOutputStream out = new java.io.FileOutputStream(new java.io.File(logs, "prepare_errors.txt"))) {
                    out.write(prepareErrors.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
                } catch (Exception ignored) {
                }
            }
        }
        try {
            // Read by runtime/src/platform/host_platform.cpp before anything else starts.
            Os.setenv("WIICOMPILED_RUNTIME_DIR", AppFiles.runtimeDir(this).getAbsolutePath(), true);
            Os.setenv("WIICOMPILED_DATA_DIR", AppFiles.dataDir(this).getAbsolutePath(), true);
            // Read mode: the game file, opened here (the system picker's grant is the app's, not a path
            // the game could open) and kept open while the game runs; the runtime reads it in place.
            final android.net.Uri source = AppFiles.gameSource(this);
            if (source != null) {
                try {
                    gameFile = getContentResolver().openFileDescriptor(source, "r");
                } catch (Exception e) {
                    Log.e(TAG, "could not open the game file " + source, e);
                }
                // Not opened: fd -1, so the game says the file can't be opened rather than that no folder is set.
                Os.setenv("BASARA_DVD_IMAGE", "/proc/self/fd/" + (gameFile != null ? gameFile.getFd() : -1), true);
            }
            // Written by the Vulkan renderer when the GPU stops responding (GpuDrivers.checkGpuLost).
            Os.setenv("AURORA_GPU_LOST_FILE", GpuDrivers.gpuLostFile(this).getAbsolutePath(), true);
            // Written by the runtime when the game's files can't be read (DamagedFile). One from an earlier run was
            // the launcher's to show before this start.
            //noinspection ResultOfMethodCallIgnored
            DamagedFile.note(this).delete();
            Os.setenv("BASARA_DAMAGED_FILE_NOTE", DamagedFile.note(this).getAbsolutePath(), true);
            if (logs != null) Os.setenv("BASARA_LOG_DIR", logs.getAbsolutePath(), true);
            // Named in the native crash record (crash/crash_native.txt) with libmain's build id.
            Os.setenv("BASARA_APP_VERSION", BuildConfig.VERSION_NAME, true);
            // Save states (experimental): the slots' folder, and the patch in use (a state belongs to one).
            Os.setenv("BASARA_STATE_DIR", stateDir().getAbsolutePath(), true);
            Os.setenv("BASARA_STATE_PATCH", statePatch(), true);
            // HD Textures keeps its own cache folder; without Custom Textures it is the only one indexed.
            // A mod with its own textures (Mods.texturePacks) needs the index too, Custom Textures or not.
            final boolean replacing = settings.customTextures() || !Mods.texturePacks(this, settings).isEmpty();
            final java.io.File hdCache = settings.hdTextures() != 0 ? AppFiles.hdCacheDir() : null;
            final java.io.File textures = replacing ? AppFiles.textureDir() : hdCache;
            if (textures != null) Os.setenv("BASARA_TEXTURE_DIR", textures.getAbsolutePath(), true);
            // The mods' own packs first, then only the texture mods ticked in Settings, in their order (TexturePacks).
            if (replacing && textures != null) {
                Os.setenv("BASARA_TEXTURE_PACKS", TexturePacks.gamePacks(this, settings, textures), true);
            }
            // Dumps and Save On-Screen Textures go to Textures/Dump, Custom Textures on or not; Session Folders
            // and Texture Creator Mode (texture_replacement.cpp). Named, not made: texture_replacement.cpp makes the
            // folder at its first dump, so a player who never dumps gets no Textures folder from this.
            final java.io.File home = AppFiles.homeDir();
            if (home != null) {
                Os.setenv("AURORA_TEXTURE_DUMP_DIR",
                        new java.io.File(new java.io.File(home, "Textures"), "Dump").getAbsolutePath(), true);
            }
            Os.setenv("AURORA_DUMP_SESSION", settings.dumpTextures() && settings.dumpSessions() ? "1" : "0", true);
            Os.setenv("AURORA_TEXTURE_WATCH", settings.customTextures() && settings.textureCreator() ? "1" : "0", true);
            if (hdCache != null) Os.setenv("BASARA_HD_CACHE_DIR", hdCache.getAbsolutePath(), true);
            // Texture Size: replacements over N times their texture are halved as they load (texture_replacement.cpp).
            Os.setenv("AURORA_REPLACEMENT_MAX_SCALE", String.valueOf(settings.textureScale()), true);
            // Sustained Performance: the system holds steady clocks, so the game thread is not pinned to
            // the fastest cores and no ADPF boost is asked for (runtime/src/cpu_boost.cpp). env.txt wins.
            appliedSustained = sustainedMode();
            if (appliedSustained) Os.setenv("BASARA_CPU_BOOST", "0", false);
            if (settings.recordingAudio()) Os.setenv("BASARA_AUDIO_RECORDABLE", "1", false);
            // Performance test builds (a version name with "perf"): the frame log (every 2 s: where each
            // frame's time went, the GX and render threads, the GPU, clocks and temperatures) and the CPU
            // sampler (perf_sampler.cpp, perf-profile.txt) are on, so Send Log carries what a performance
            // analysis needs. env.txt still wins.
            if (BuildConfig.VERSION_NAME.contains("perf")) {
                Os.setenv("BASARA_LOG_FPS", "1", false);
                Os.setenv("BASARA_PERF_SAMPLER", "1", false);
            }
            // Low RAM (ARMSX2 caps its texture pools on weak phones): a smaller cache for replaced textures.
            // texture_replacement.cpp keeps 256 MB at 4.5 GB or less on its own and takes this only as a lower
            // cap, so 512 here was 256 in effect.
            final long ram = DeviceProfile.ramMb(this);
            if (ram > 0 && ram < 4608) Os.setenv("AURORA_REPLACEMENT_CACHE_MB", settings.hdTextures() != 0 ? "192" : "256", false);
            // Upload Memory: Auto leaves the choice to the start-up measurement (vk_webgpu.cpp).
            if (settings.uploadMemory() != 0) {
                Os.setenv("AURORA_VK_CACHED_STAGING", settings.uploadMemory() == 2 ? "1" : "0", false);
            }
            // WebGPU 1.0 (aurora10/) was never made safe for the 1.2 GX overlap (frame sync 0: the game's
            // next frame runs while the GX thread still draws the last), so it keeps the 1.1 sync: the
            // frame waits for the GX thread at its top. env.txt wins.
            if (GpuDrivers.useRenderer10(this, settings)) Os.setenv("BASARA_GX_FRAME_SYNC", "2", false);
            // SDL_GameControllerDB's Android mappings (assets/runtime/gamecontrollerdb.txt, copied with the
            // runtime): SDL reads it when it starts its gamepads, so pads it has no built-in entry for (PS3
            // clones, cheap Bluetooth pads, 8BitDo modes) get their buttons and sticks named.
            Os.setenv("SDL_GAMECONTROLLERCONFIG_FILE",
                    new java.io.File(AppFiles.runtimeDir(this), "gamecontrollerdb.txt").getAbsolutePath(), true);
            // SDL's own USB drivers (HIDAPI) off, but the Wii Remote and GameCube adapter ones (wii_remote_input.cpp):
            // a HIDAPI driver that knows a pad's USB ids (Xbox-mode pads, USB-C clip-ons) takes it and SDL then
            // drops the Android device, while without USB permission HIDAPI never opens it either, so the game
            // saw no gamepad (RE4Wii-Android #19/#22, SB3 Utage 1.0.7.2, the same SDL 3.4.4). Android reads
            // those pads itself. env.txt wins.
            Os.setenv("SDL_JOYSTICK_HIDAPI", "0", true);
            Os.setenv("SDL_JOYSTICK_HIDAPI_WII", "1", true);
            Os.setenv("SDL_JOYSTICK_HIDAPI_GAMECUBE", "1", true);
            try {
                // For the log's device line: the screen's refresh rate.
                Os.setenv("BASARA_DISPLAY_HZ", String.valueOf(Math.round((android.os.Build.VERSION.SDK_INT >= 30 ? getDisplay()
                        : getWindowManager().getDefaultDisplay()).getRefreshRate())), true);
            } catch (Exception ignored) {
            }
        } catch (Exception e) {
            Log.e(TAG, "could not prepare the game's files", e);
            Toast.makeText(this, "Could not prepare the game's files: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
        // Android draws the touch controls and menus on the GPU (the manifest leaves it off here), except
        // on PowerVR Rogue: its GLES driver aborted in that drawing beside the game's Vulkan after a long
        // session (vivo 1901, GE8320, 2026-12-17 tester log), so there they are drawn on the CPU.
        if (!DeviceProfile.powerVrRogue(settings.gpuName())) {
            getWindow().setFlags(WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                    WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED);
        }
        super.onCreate(savedInstanceState);
        applyDisplayResolution();
        nativeReady = !SDLActivity.mBrokenLibraries;
        if (nativeReady) {
            nativeSetDeviceName(deviceName());
        }
        final android.hardware.input.InputManager inputManager = getSystemService(android.hardware.input.InputManager.class);
        if (inputManager != null) inputManager.registerInputDeviceListener(loosePadListener, null);
        // LAN rooms are found with broadcasts, which many Wi-Fi drivers drop unless an app holds this.
        final WifiManager wifi = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
        if (wifi != null) {
            multicastLock = wifi.createMulticastLock("basara-lan");
            multicastLock.setReferenceCounted(false);
            multicastLock.acquire();
        }

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        touch = new TouchControlsView(this);
        touch.setListener(this);
        applyControlSettings();
        addContentView(touch, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        motion = new MotionInput(this, this);
        layoutEditor = new LayoutEditor(this, touch, new LayoutEditor.Host() {
            @Override public AppSettings settings() { return settings; }
            @Override public void onEditorClosed() { resumeFromMenu(); }
        });
    }

    /** The touch layout editor, over the paused game (it carries on when the editor closes). */
    void startLayoutEdit() {
        touch.release();
        menuOpen = true;
        setMenuPause(true);
        layoutEditor.open();
    }

    // --- the in-app recorder ----------------------------------------------------------------------

    private final android.os.Handler recTick = new android.os.Handler(android.os.Looper.getMainLooper());
    /**
     * "● REC 1:23" in the top corner while the in-app recorder runs (GameRecorder); a tap stops it. A view of
     * its own over the touch controls rather than one of their buttons as in Utage: B2H's TouchControlsView
     * went its own way (Look styles, motion), and the badge needs no layout slot.
     */
    private android.widget.TextView recBadge;

    /** Record in the pause menu: starts a recording, or ends the one running. */
    void toggleRecording() {
        if (GameRecorder.recording()) {
            stopRecording();
            return;
        }
        final String problem = GameRecorder.start(this, settings.recordQuality());
        if (problem != null) {
            Toast.makeText(this, problem, Toast.LENGTH_LONG).show();
            return;
        }
        recTick.removeCallbacks(tickRecording);
        recTick.post(tickRecording);
    }

    private final Runnable tickRecording = new Runnable() {
        @Override
        public void run() {
            final long ms = GameRecorder.elapsedMs();
            showRecordTime(ms);
            if (ms >= 0) recTick.postDelayed(this, 500);
        }
    };

    /** The REC badge with the time, or gone at -1. */
    private void showRecordTime(long ms) {
        if (ms < 0) {
            if (recBadge != null) recBadge.setVisibility(android.view.View.GONE);
            return;
        }
        if (recBadge == null) {
            recBadge = Look.badge(this, "", Look.WASHI, 0xB3420F12, Look.ERROR);
            recBadge.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 12);
            recBadge.setContentDescription(Tr.t("Stop Recording"));
            recBadge.setOnClickListener(v -> stopRecording());
            final android.widget.FrameLayout.LayoutParams params = new android.widget.FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                    android.view.Gravity.TOP | android.view.Gravity.END);
            params.topMargin = Ui.dp(this, 8);
            params.rightMargin = Ui.dp(this, 12);
            addContentView(recBadge, params);
        }
        final long s = ms / 1000;
        recBadge.setText(String.format(java.util.Locale.ROOT, "● REC %d:%02d", s / 60, s % 60));
        recBadge.setVisibility(android.view.View.VISIBLE);
        recBadge.bringToFront();
    }

    /** Ends the recording; the file is finished off the UI thread, then named in a toast. */
    private void stopRecording() {
        if (!GameRecorder.recording()) return;
        recTick.removeCallbacks(tickRecording);
        showRecordTime(-1);
        final Context app = getApplicationContext();
        new Thread(() -> {
            final java.io.File saved = GameRecorder.stop(app);
            runOnUiThread(() -> showSaved(app, saved));
        }, "Game recorder stop").start();
    }

    private static void showSaved(Context context, java.io.File saved) {
        Toast.makeText(context, saved != null
                ? Tr.t("Recording saved: ") + saved.getAbsolutePath().replace("/storage/emulated/0/", "")
                : Tr.t("The recording was empty."), Toast.LENGTH_LONG).show();
    }

    /**
     * SDL is linked into libmain.so, so that one library is all there is to load. Renderer WebGPU 1.0
     * loads libmain10.so instead: the same runtime built with the 1.0 renderer (aurora10/).
     */
    @Override
    protected String[] getLibraries() {
        final AppSettings s = settings != null ? settings : new AppSettings(this);
        final String lib = GpuDrivers.useRenderer10(this, s) ? "main10" : "main";
        Log.i(TAG, "loading lib" + lib + ".so");
        return new String[] {lib};
    }

    // The game's menus take taps and the remote hides while they are up; it comes back a moment
    // after they go, so it doesn't blink while one menu screen hands over to the next.
    private final android.os.Handler menuPoll = new android.os.Handler(android.os.Looper.getMainLooper());
    private long lastTapScreen;
    private long lastBattery = -100000;
    private boolean menuOpen;
    private boolean tagBridge = true;  // nativeTagBattle is in libmain.so (an older one lacks it)
    private LayoutEditor layoutEditor;

    private void setMenuPause(boolean paused) {
        if (!nativeReady) return;
        try {
            nativeSetMenuPause(paused);
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "menu pause bridge missing from libmain.so", e);
        }
    }

    private void pushBattery() {
        final Intent battery = registerReceiver(null,
                new android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (battery == null) return;
        final int level = battery.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL, -1);
        final int scale = battery.getIntExtra(android.os.BatteryManager.EXTRA_SCALE, 100);
        final int temp = battery.getIntExtra(android.os.BatteryManager.EXTRA_TEMPERATURE, -10);
        try {
            nativeSetBattery(level >= 0 && scale > 0 ? level * 100 / scale : -1, temp / 10f);
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "battery bridge missing from libmain.so", e);
        }
    }

    private final Runnable pollMenu = new Runnable() {
        @Override
        public void run() {
            final long now = android.os.SystemClock.uptimeMillis();
            if (nativeReady) {
                // The game's settings window: keep its choices, the config is rewritten at each start.
                final float[] changed = nativeTakeSettings();
                if (changed != null) {
                    settings.setResolutionScale(changed[0]);
                    settings.setShowFps(changed[1] > 0.5f);
                    if (changed.length > 2) settings.setAspectMode(Math.round(changed[2]));
                    if (changed.length > 3) settings.setSpinningCoins(changed[3] > 0.5f);
                    if (changed.length > 4) settings.setFrameGraph(changed[4] > 0.5f);
                    if (changed.length > 5) settings.setVSync(changed[5] > 0.5f);
                }
            }
            if (nativeReady && now - lastBattery > 10000) {
                lastBattery = now;
                pushBattery();
            }
            if (nativeReady && nativeTapScreen()) {
                lastTapScreen = now;
                touch.setMenuMode(true);
            } else if (now - lastTapScreen > 600) {
                touch.setMenuMode(false);
            }
            if (nativeReady && tagBridge) {
                try {
                    touch.setTagBattle(nativeTagBattle());
                } catch (UnsatisfiedLinkError e) {
                    tagBridge = false;
                    Log.e(TAG, "tag battle bridge missing from libmain.so", e);
                }
            }
            menuPoll.postDelayed(this, 100);
        }
    };

    @Override
    public void onTap(float x, float y) {
        if (nativeReady) nativeTap(x, y);
    }

    @Override
    public void onPointer(float x, float y, boolean held) {
        if (nativeReady) nativePointer(x, y, held);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (nativeReady) {
            nativeSetBackground(false);  // the game carries on where it stopped
            if (menuOpen) setMenuPause(true);  // ...unless its menu is still open
            // Back from the start screen (an update check): read the settings file again, it may
            // have been written from the other process.
            settings = new AppSettings(this);
            applyNativeSettings();
        }
        applyControlSettings();
        getWindow().setSustainedPerformanceMode(sustainedMode());
        menuPoll.removeCallbacks(pollMenu);
        menuPoll.post(pollMenu);
        hideSystemBars();
        if (motion != null) {
            motion.start(settings.motionTilt(), settings.motionShake());
        }
    }

    /** The mods' layer builds at most this much in the game's own start (the launcher shows progress for more). */
    private static final long MODS_BUILD_HERE_MAX = 48L << 20;

    /** The fallback layer build (prepare block): small ones now, else this start goes without mods. */
    private void prepareMods() throws java.io.IOException {
        if (!AppFiles.hasFileAccess(this) || !Mods.needsBuild(this, settings) || Mods.skippedRecently(this, settings)) return;
        if (Mods.buildSize(this, settings) > MODS_BUILD_HERE_MAX) {
            Toast.makeText(this, Tr.t("Mods are off for this start: start the game from the app's first page to "
                    + "prepare them."), Toast.LENGTH_LONG).show();
            return;
        }
        try {
            Mods.build(this, settings, null, new java.util.concurrent.atomic.AtomicBoolean());
        } catch (java.io.IOException e) {
            Log.w(TAG, "mods' layer not made", e);
            Toast.makeText(this, Tr.t("Mods are off for this start: ") + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    /** Settings > Textures > Import Mod picks its .zip with the system's picker (TextureImport). */
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        TextureImport.onResult(this, requestCode, resultCode, data);
    }

    @Override
    protected void onPause() {
        // Leaving the app ends a recording, with its file finished before the game pauses (or the
        // process ends, on Quit).
        if (GameRecorder.recording()) {
            recTick.removeCallbacks(tickRecording);
            showRecordTime(-1);
            showSaved(getApplicationContext(), GameRecorder.stop(this));
        }
        if (nativeReady) {
            // Before SDL's pause stops the game thread: let the game write its backup Quick Save (in
            // case Android ends the app while it is away) and pause itself. Bounded: a save that takes
            // longer is simply not published (the NAND only commits closed files).
            nativeSetBackground(true);
            final long until = android.os.SystemClock.uptimeMillis() + SUSPEND_WAIT_MS;
            while (!nativeGamePaused() && android.os.SystemClock.uptimeMillis() < until) {
                try {
                    Thread.sleep(10);
                } catch (InterruptedException e) {
                    break;
                }
            }
        }
        // The save the game has written so far, copied out of app storage (an uninstall deletes it).
        final android.content.Context app = getApplicationContext();
        new Thread(() -> SaveData.autoBackup(app), "save-copy").start();
        menuPoll.removeCallbacks(pollMenu);
        menuPoll.removeCallbacks(startHeld);  // Start held as the app left: no menu over the home screen
        if (motion != null) motion.stop();
        if (touch != null) touch.release();
        super.onPause();
    }

    /** Sustained Performance as the CPU boost has it now (set at start by BASARA_CPU_BOOST). */
    private boolean appliedSustained;
    /** Read mode's game file, open for as long as this process (the game) lives. */
    private static android.os.ParcelFileDescriptor gameFile;

    private boolean sustainedMode() {
        return settings.sustainedPerformance() && AppSettings.sustainedSupported(this);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideSystemBars();
        } else if (touch != null) {
            touch.release();  // a dialog or the shade took the screen: let go of every button
        }
    }

    @Override
    public void onBackPressed() {
        onMenu();
    }

    /** How long Start is held to open the menu. */
    private static final long START_HOLD_MS = 600;
    /** The press of Start being held (a copy: the system reuses its events). */
    private android.view.KeyEvent startPress;

    /**
     * Start held: the game is let go of the Classic + it has held since the press, then the menu opens.
     * (The menu's window taking the focus makes Android cancel the key for this one as well; the release
     * here does not wait on that.)
     */
    private final Runnable startHeld = () -> {
        if (menuOpen || isFinishing() || startPress == null) return;
        if (fromLoosePad(startPress)) {
            SDLControllerManager.loosePadUp(android.view.KeyEvent.KEYCODE_BUTTON_START);  // the stand-in's START
        } else {
            super.dispatchKeyEvent(android.view.KeyEvent.changeAction(startPress, android.view.KeyEvent.ACTION_UP));
        }
        startPress = null;
        openMenu(true);
    };

    /** SDL takes the Back key as keyboard input before onBackPressed: the Back menu gets it first. */
    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        if (event.getKeyCode() == android.view.KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == android.view.KeyEvent.ACTION_UP && !event.isCanceled()) {
                openMenu(PauseMenu.fromPad(event));
            }
            return true;
        }
        // Start held for a moment opens the menu too: a gamepad without a Back key had no way in but the
        // touch gear. The press still reaches the game as the Classic + (its own pause), so a short press
        // is exactly what it was.
        if (event.getKeyCode() == android.view.KeyEvent.KEYCODE_BUTTON_START) {
            if (event.getAction() == android.view.KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                startPress = new android.view.KeyEvent(event);
                menuPoll.removeCallbacks(startHeld);
                menuPoll.postDelayed(startHeld, START_HOLD_MS);
            } else if (event.getAction() == android.view.KeyEvent.ACTION_UP) {
                startPress = null;
                menuPoll.removeCallbacks(startHeld);
            }
        }
        // L3 (the left stick's click; a Classic Controller has none): the camera zoom, unless the
        // player gave it to a Classic button in Gamepad Buttons.
        if (event.getKeyCode() == android.view.KeyEvent.KEYCODE_BUTTON_THUMBL
                && !GamepadButtons.usesSource(settings, "leftstick")) {
            if (event.getAction() == android.view.KeyEvent.ACTION_UP && !event.isCanceled()) onZoom();
            return true;
        }
        // A pad SDL never made a joystick: its buttons and D-pad go to the stand-in gamepad (toLoosePad).
        final int code = event.getKeyCode();
        if ((android.view.KeyEvent.isGamepadButton(code)
                || (code >= android.view.KeyEvent.KEYCODE_DPAD_UP && code <= android.view.KeyEvent.KEYCODE_DPAD_RIGHT))
                && fromLoosePad(event)) {
            if (event.getRepeatCount() == 0 && toLoosePad(event)) {
                if (event.getAction() == android.view.KeyEvent.ACTION_DOWN) {
                    SDLControllerManager.loosePadDown(code);
                } else if (event.getAction() == android.view.KeyEvent.ACTION_UP) {
                    SDLControllerManager.loosePadUp(code);
                }
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    // A PlayStation pad's touchpad (DualShock 4, DualSense): Android reports its click as a mouse click at the
    // pointer, from the pad's own input device (merged with it on a Poco X6, Android 16) or from a "... Touchpad"
    // one beside it, so it was no gamepad button and could tap the touch controls. The click is that pad's START,
    // as Options is (SB3 Utage 932fafe); the pointer's moves and taps stay out of the game.
    private int touchpadStartPad = -1;  // the pad whose START the touchpad holds down, -1 none

    /** The pad (SDL device id) whose touchpad sent `event`, or -1 when it came from no pad's touchpad. */
    private static int padOfTouchpad(android.view.MotionEvent event) {
        if (!event.isFromSource(android.view.InputDevice.SOURCE_MOUSE)
                && !event.isFromSource(android.view.InputDevice.SOURCE_TOUCHPAD)) return -1;
        final android.view.InputDevice device = event.getDevice();
        if (device == null) return -1;
        final int gamepad = android.view.InputDevice.SOURCE_GAMEPAD;
        if ((device.getSources() & gamepad) == gamepad) return device.getId();
        if (device.getVendorId() != 0x054c) return -1;  // Sony: its pad listed apart from the touchpad
        for (int id : android.view.InputDevice.getDeviceIds()) {
            final android.view.InputDevice pad = android.view.InputDevice.getDevice(id);
            if (pad != null && (pad.getSources() & gamepad) == gamepad && pad.getVendorId() == device.getVendorId()
                    && pad.getProductId() == device.getProductId()) return id;
        }
        return -1;
    }

    /** True when `event` was a pad touchpad's: its click pressed or let go of START, the rest is dropped. */
    private boolean padTouchpad(android.view.MotionEvent event) {
        final int pad = padOfTouchpad(event);
        if (pad < 0) return false;
        final boolean pressed = (event.getButtonState() & android.view.MotionEvent.BUTTON_PRIMARY) != 0
                && event.getActionMasked() != android.view.MotionEvent.ACTION_CANCEL;
        if (pressed && touchpadStartPad < 0) {
            touchpadStartPad = pad;
            SDLControllerManager.onNativePadDown(pad, android.view.KeyEvent.KEYCODE_BUTTON_START);
        } else if (!pressed && touchpadStartPad >= 0) {
            SDLControllerManager.onNativePadUp(touchpadStartPad, android.view.KeyEvent.KEYCODE_BUTTON_START);
            touchpadStartPad = -1;
        }
        return true;
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent event) {
        if (padTouchpad(event)) return true;
        return super.dispatchTouchEvent(event);
    }

    /** The sticks, triggers and hat of a pad SDL never made a joystick: to the stand-in gamepad (toLoosePad). */
    @Override
    public boolean dispatchGenericMotionEvent(android.view.MotionEvent event) {
        if (padTouchpad(event)) return true;
        if (event.isFromSource(android.view.InputDevice.SOURCE_JOYSTICK)
                && event.getActionMasked() == android.view.MotionEvent.ACTION_MOVE
                && !SDLControllerManager.isDeviceSDLJoystick(event.getDeviceId())) {
            if (toLoosePad(event)) {
                SDLControllerManager.looseAxes(
                        event.getAxisValue(android.view.MotionEvent.AXIS_X),
                        event.getAxisValue(android.view.MotionEvent.AXIS_Y),
                        event.getAxisValue(android.view.MotionEvent.AXIS_Z),
                        event.getAxisValue(android.view.MotionEvent.AXIS_RZ),
                        Math.max(event.getAxisValue(android.view.MotionEvent.AXIS_LTRIGGER),
                                event.getAxisValue(android.view.MotionEvent.AXIS_BRAKE)),
                        Math.max(event.getAxisValue(android.view.MotionEvent.AXIS_RTRIGGER),
                                event.getAxisValue(android.view.MotionEvent.AXIS_GAS)));
                SDLControllerManager.looseHat(Math.round(event.getAxisValue(android.view.MotionEvent.AXIS_HAT_X)),
                        Math.round(event.getAxisValue(android.view.MotionEvent.AXIS_HAT_Y)));
            }
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    /**
     * Gamepad keys from a device SDL never made a joystick: no device behind them (a phone's game mode or a
     * key-mapping app passing a pad on) or one SDLControllerManager.isDeviceSDLJoystick turns down. Such a
     * pad worked in Gamepad Buttons, which reads these key events itself, and did nothing in the game.
     */
    private static boolean fromLoosePad(android.view.KeyEvent event) {
        final int source = event.getSource();
        return ((source & android.view.InputDevice.SOURCE_GAMEPAD) == android.view.InputDevice.SOURCE_GAMEPAD
                || (source & android.view.InputDevice.SOURCE_JOYSTICK) == android.view.InputDevice.SOURCE_JOYSTICK)
                && !SDLControllerManager.isDeviceSDLJoystick(event.getDeviceId());
    }

    /**
     * Such input feeds a stand-in gamepad inside SDL (SDLControllerManager.LOOSE_ID), as NFS MW Android's
     * loose controller and RE4Wii-Android's virtual pad take a pad SDL rejected, so SDL's mapping and the
     * Gamepad Buttons map apply to it as to any pad. False (the event is dropped) before SDL is up.
     */
    private boolean toLoosePad(android.view.InputEvent event) {
        if (!SDLControllerManager.looseAvailable()) return false;
        if (SDLControllerManager.feedLooseGamepad(event.getDeviceId())) {
            final android.view.InputDevice device = event.getDevice();
            SDLControllerManager.consoleLine(device == null
                    ? "[android] stand-in gamepad for input with no device (id " + event.getDeviceId() + ", source 0x"
                            + Integer.toHexString(event.getSource()) + ")"
                    : String.format(java.util.Locale.ROOT,
                            "[android] stand-in gamepad for %s (id %d, %04x:%04x, sources 0x%x)",
                            device.getName(), device.getId(), device.getVendorId(), device.getProductId(),
                            device.getSources()));
        }
        return true;
    }

    /** The stand-in gamepad goes when the device that fed it does. */
    private final android.hardware.input.InputManager.InputDeviceListener loosePadListener =
            new android.hardware.input.InputManager.InputDeviceListener() {
                @Override
                public void onInputDeviceAdded(int deviceId) {
                }

                @Override
                public void onInputDeviceRemoved(int deviceId) {
                    SDLControllerManager.looseDeviceRemoved(deviceId);
                }

                @Override
                public void onInputDeviceChanged(int deviceId) {
                }
            };

    /**
     * What this process cannot do itself (LauncherActivity.ACTION_*): a new game file, an update check,
     * a save import. The start screen does it and opens the game again; `file` goes with an import.
     */
    void toLauncher(String action, String file) {
        final Intent intent = launcherIntent().putExtra(LauncherActivity.EXTRA_ACTION, action);
        if (file != null) intent.putExtra(LauncherActivity.EXTRA_FILE, file);
        startActivity(intent);
    }

    /** Opened through RecompLauncher (LauncherActivity.EXTRA_RECOMPLAUNCHER), at start or when brought back. */
    private boolean recompLauncher;

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (LauncherActivity.fromRecompLauncher(intent)) recompLauncher = true;
    }

    /** To the start screen, with RecompLauncher's mark when the game came from there (no update check then). */
    private Intent launcherIntent() {
        final Intent intent = new Intent(this, LauncherActivity.class);
        if (recompLauncher || LauncherActivity.fromRecompLauncher(getIntent())) {
            intent.putExtra(LauncherActivity.EXTRA_RECOMPLAUNCHER, "1");
        }
        return intent;
    }

    /** "Restart": the game starts again in a fresh process, so settings read at start apply. */
    void confirmRestart(Runnable cancelled) {
        // What Restart will change: the restart-only settings set since the game started.
        final StringBuilder text = new StringBuilder(Tr.t("Restart the game? Progress since your last save is lost."));
        final java.util.Map<String, String> pending = SettingsMenu.pendingRestarts();
        if (!pending.isEmpty()) {
            text.append("\n\n").append(Tr.t("Will change:"));
            for (java.util.Map.Entry<String, String> e : pending.entrySet()) {
                text.append("\n• ").append(e.getKey()).append(": ").append(e.getValue());
            }
        }
        new Sheet(this, Tr.t("Restart"), text.toString())
                .action(Tr.t("Restart"), null, true, false, this::restartGame)
                .action(Tr.t("Cancel"), null, false, false, cancelled)
                .onCancel(cancelled)
                .show();
    }

    /** "Quit": asked first, like Restart, since progress since the last save goes. */
    void confirmQuit() {
        new Sheet(this, Tr.t("Quit"), Tr.t("Quit the game? Progress since your last save is lost."))
                .action(Tr.t("Quit"), null, true, false, this::quitApp)
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    void restartGame() {
        if (nativeReady && nativeSessionActive()) nativePrepareToLeave();  // the host keeps the session's progress
        restartForSession();
    }

    // --- Save states (experimental) ----------------------------------------------------------------

    /**
     * Save states are shown in this menu: switched on (Settings > System, or BASARA_SAVESTATE=1 in env.txt,
     * which also wins with 0), the runtime there, and no LAN game (they would part the devices' games).
     */
    boolean saveStatesShown(boolean inSession) {
        if (inSession || !nativeReady) return false;
        final String env = DevTools.env("BASARA_SAVESTATE");
        if (env != null && !env.isEmpty()) return !env.equals("0");
        return settings.saveStates();
    }

    /** Save states could be switched on from this menu: the runtime there, no LAN game, env.txt not set to 0. */
    boolean saveStatesOffered(boolean inSession) {
        if (inSession || !nativeReady) return false;
        final String env = DevTools.env("BASARA_SAVESTATE");
        return env == null || env.isEmpty() || !env.equals("0");
    }

    /** The pause screen's Save State button switched them on (Settings > System switches them off again). */
    void switchOnSaveStates() {
        settings.setSaveStates(true);
    }

    /** Basara2Heroes/States (the app's own folder without "All files access"). */
    private java.io.File stateDir() {
        final java.io.File home = AppFiles.homeSub("States");
        return home != null ? home : new java.io.File(AppFiles.dataDir(this), "States");
    }

    /** The translation patch in use as a state records it: "<id> <version>", or "none" (a state belongs to one). */
    private String statePatch() {
        // With mods played, "+m:<first 8 of the layer key>" after it (Mods.stateTag, as Utage does), so a state made
        // with other mods (other members in the archives) is told apart.
        final String id = settings.activePatch();
        final String mods = Mods.stateTag(this, settings);
        if (id == null || id.isEmpty()) return "none" + mods;
        final GamePatch.Info info = GamePatch.installed(this, id);
        return id + " " + (info != null ? info.version : "?") + mods;
    }

    private static String stateScene(String scene) {
        switch (scene) {
            case "battle": return Tr.t("Battle");
            case "battle-cutscene": return Tr.t("Battle cutscene");
            default: return Tr.t("Menu");
        }
    }

    /** A slot's file: Basara2Heroes/States/slot<N><ext> (.sbs the state, .json its summary). */
    private java.io.File stateFile(int slot, String ext) {
        return new java.io.File(stateDir(), "slot" + slot + ext);
    }

    /** The longest name Rename takes. */
    private static final int STATE_NAME_MAX = 40;

    /** What a filled slot's summary says (slotN.json: the runtime writes it at each save, Rename adds "name"). */
    private static final class StateSlot {
        /** Given with Rename; "" for none (states saved before Rename existed have none). */
        String name = "";
        /** The default label: the scene, then the date and time it was saved. */
        String label;
        /** Another patch or app version made it; null when this one did. */
        String note;
        /** The summary could be read (Rename rewrites it, so it needs one). */
        boolean readable = true;

        /** The line under the slot's name in the menu. */
        String shown() {
            return note == null ? label : label + " · " + note;
        }

        /** A sheet's subtitle: the name (when there is one) over the label. */
        String about() {
            return name.isEmpty() ? shown() : name + "\n" + shown();
        }
    }

    private static org.json.JSONObject readStateJson(java.io.File json) throws Exception {
        final byte[] bytes = java.nio.file.Files.readAllBytes(json.toPath());
        return new org.json.JSONObject(new String(bytes, java.nio.charset.StandardCharsets.UTF_8));
    }

    /** Slot `slot`'s summary, or null while it is empty. */
    private StateSlot stateSlot(int slot) {
        final java.io.File json = stateFile(slot, ".json");
        if (!json.isFile() || !stateFile(slot, ".sbs").isFile()) return null;
        final StateSlot s = new StateSlot();
        try {
            final org.json.JSONObject o = readStateJson(json);
            final java.util.Date when = new java.util.Date(o.optLong("time") * 1000L);
            s.label = stateScene(o.optString("scene")) + " · "
                    + android.text.format.DateFormat.getMediumDateFormat(this).format(when) + " "
                    + android.text.format.DateFormat.getTimeFormat(this).format(when);
            s.name = cleanStateName(o.optString("name"));
            if (!o.optString("patch").equals(statePatch())) s.note = Tr.t("other patch");
            else if (!o.optString("app").equals(BuildConfig.VERSION_NAME)) s.note = Tr.t("other app version");
        } catch (Exception e) {
            s.label = Tr.t("Unreadable");
            s.readable = false;
        }
        return s;
    }

    /** A name as kept: one line, no control characters, at most STATE_NAME_MAX long, trimmed. */
    private static String cleanStateName(String name) {
        if (name == null) return "";
        final StringBuilder out = new StringBuilder();
        for (int i = 0; i < name.length(); ++i) {
            final char c = name.charAt(i);
            out.append(Character.isISOControl(c) ? ' ' : c);
        }
        String clean = out.toString().trim();
        if (clean.length() > STATE_NAME_MAX) clean = clean.substring(0, STATE_NAME_MAX).trim();
        return clean;
    }

    /** The menu showing the slots (stateRows), drawn again when a save finishes while it is open. */
    private SettingsMenu stateMenu;
    /** The slot a save or load was asked for and not answered yet; 0 for none. */
    private int stateOpSlot;
    /** The name the slot had when a save over it was asked for: put back into the new summary once saved. */
    private String stateOpName = "";

    /**
     * Settings > Save State in the game: a row a slot, with Save, Load, Delete and Rename. Saving needs no name
     * (the row shows the scene and time); Rename gives it one afterwards. The note follows the rows, so the
     * slots stay in view on a short phone.
     */
    void stateRows(SettingsMenu rows) {
        stateMenu = rows;
        final String[] labels = {Tr.t("Save"), Tr.t("Load"), Tr.t("Delete"), Tr.t("Rename")};
        final int[] kinds = {SettingsMenu.BUTTON_GOLD, SettingsMenu.BUTTON_GOLD, SettingsMenu.BUTTON_DANGER,
                SettingsMenu.BUTTON_PLAIN};
        for (int i = 1; i <= 3; ++i) {
            final int slot = i;
            final StateSlot s = stateSlot(slot);
            final String title = Tr.t("Slot") + " " + slot + (s != null && !s.name.isEmpty() ? " · " + s.name : "");
            rows.buttonsRow(title, s != null ? s.shown() : Tr.t("Empty"), labels, kinds, new Runnable[] {
                    () -> saveState(slot, s, rows),
                    s == null ? null : () -> confirmStateLoad(slot, s, rows),
                    s == null ? null : () -> confirmStateDelete(slot, s, rows),
                    s == null || !s.readable ? null : () -> renameState(slot, s, rows)});
        }
        rows.noteRow(Tr.t("(Experimental) A save state keeps the whole game at this moment. It is made or "
                + "loaded at the game's next frame, not during a loading screen or a movie, and never in a LAN game. "
                + "Your game save is backed up before every load (Basara2Heroes/States/nand_backup); loading an older "
                + "state and then saving in the game replaces newer progress. A state loads only in this app "
                + "version, with the same game file and patch."), Ui.MUTED);
    }

    /** Save: at once into an empty slot, after a confirmation over a used one (which keeps its name). */
    private void saveState(int slot, StateSlot s, SettingsMenu rows) {
        if (s == null) {
            startStateOp(1, slot, rows, "");
            return;
        }
        final Sheet sheet = new Sheet(this, Tr.t("Overwrite slot") + " " + slot + "?", s.about());
        if (!s.name.isEmpty()) sheet.paragraph(Tr.t("The slot keeps its name."));
        sheet.action(Tr.t("Save"), null, true, false, () -> startStateOp(1, slot, rows, s.name))
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    private void confirmStateLoad(int slot, StateSlot s, SettingsMenu rows) {
        new Sheet(this, Tr.t("Load slot") + " " + slot + "?", s.about())
                .paragraph(Tr.t("The game goes back to that moment. Progress since then is lost unless "
                        + "you save in the game first."))
                .action(Tr.t("Load"), null, true, false, () -> startStateOp(2, slot, rows, ""))
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /** Delete: the slot's state and summary go, after a confirmation; the game's own save is not touched. */
    private void confirmStateDelete(int slot, StateSlot s, SettingsMenu rows) {
        new Sheet(this, Tr.t("Delete slot") + " " + slot + "?", s.about())
                .paragraph(Tr.t("The save state is removed for good. Your game save stays as it is."))
                .action(Tr.t("Delete"), null, true, true, () -> {
                    if (stateOpRunning()) return;
                    if (!deleteState(slot)) {
                        Toast.makeText(this, Tr.t("Could not delete the slot."), Toast.LENGTH_LONG).show();
                    }
                    rows.refresh(SettingsMenu.STATES);
                })
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    /** Removes slot `slot`'s files (and what an interrupted write left); true when it is empty after. */
    private boolean deleteState(int slot) {
        for (String ext : new String[] {".sbs", ".json", ".sbs.tmp", ".json.tmp", ".name.tmp"}) {
            final java.io.File file = stateFile(slot, ext);
            if (file.exists() && !file.delete()) Log.w(TAG, "save state: could not delete " + file);
        }
        final boolean empty = !stateFile(slot, ".sbs").exists() && !stateFile(slot, ".json").exists();
        Log.i(TAG, "save state: slot " + slot + (empty ? " deleted" : " not deleted"));
        return empty;
    }

    /** Rename: a name for a used slot, kept in its summary; an empty one brings the scene and time back. */
    private void renameState(int slot, StateSlot s, SettingsMenu rows) {
        if (stateOpRunning()) return;
        final android.widget.EditText input = new android.widget.EditText(this);
        input.setInputType(android.text.InputType.TYPE_CLASS_TEXT
                | android.text.InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        input.setSingleLine(true);
        input.setText(s.name);
        input.setSelectAllOnFocus(true);
        input.setHint(s.label);
        input.setTypeface(Look.body(this));
        input.setTextColor(Look.WASHI);
        input.setHintTextColor(Look.MUTED);
        input.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 16);
        input.setBackground(Look.box(this, Look.PANEL_LOW, Look.BORDER));
        input.setPadding(Look.dp(this, 12), 0, Look.dp(this, 12), 0);
        input.setMinHeight(Look.dp(this, Look.TOUCH));
        input.setFilters(new android.text.InputFilter[] {new android.text.InputFilter.LengthFilter(STATE_NAME_MAX)});
        final Runnable save = () -> {
            if (stateOpRunning()) return;
            if (!writeStateName(slot, input.getText().toString())) {
                Toast.makeText(this, Tr.t("Could not rename the slot."), Toast.LENGTH_LONG).show();
            }
            rows.refresh(SettingsMenu.STATES);
        };
        final Sheet sheet = new Sheet(this, Tr.t("Rename slot") + " " + slot, Tr.t("Leave it empty to show the "
                + "scene and time instead."))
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

    /** Puts `name` into slot `slot`'s summary ("" takes it out); the runtime never reads that field. */
    private boolean writeStateName(int slot, String name) {
        final java.io.File json = stateFile(slot, ".json");
        final java.io.File tmp = stateFile(slot, ".name.tmp");
        try {
            final org.json.JSONObject o = readStateJson(json);
            final String clean = cleanStateName(name);
            if (clean.isEmpty()) o.remove("name");
            else o.put("name", clean);
            java.nio.file.Files.write(tmp.toPath(), (o.toString() + "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
            java.nio.file.Files.move(tmp.toPath(), json.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING,
                    java.nio.file.StandardCopyOption.ATOMIC_MOVE);
            return true;
        } catch (Exception e) {
            Log.w(TAG, "save state: could not name slot " + slot, e);
            tmp.delete();
            return false;
        }
    }

    /** A save or load is still waiting for its answer: says so, and Delete and Rename wait for it. */
    private boolean stateOpRunning() {
        if (stateOpSlot == 0) return false;
        Toast.makeText(this, Tr.t("Another save or load is still running."), Toast.LENGTH_SHORT).show();
        return true;
    }

    /**
     * Asks the game for it, closes the menu (it is done at the game's next frame) and waits for the answer.
     * `keepName`: the name a save over a named slot puts back into the new summary.
     */
    private void startStateOp(int op, int slot, SettingsMenu rows, String keepName) {
        if (!nativeReady) return;
        boolean accepted;
        try {
            accepted = nativeStateRequest(op, slot);
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "save state bridge missing from libmain.so", e);
            return;
        }
        if (!accepted) {
            showStateResult(nativeStateResult());
            return;
        }
        stateOpSlot = slot;
        stateOpName = op == 1 && keepName != null ? keepName : "";
        if (rows.resumeGame != null) rows.resumeGame.run();
        // A load says nothing on screen: the game going back to that moment shows it (the owner's call,
        // 2026-12-17). A failed or refused load still says why.
        if (op == 1) Toast.makeText(this, Tr.t("Saving state to slot") + " " + slot + "…", Toast.LENGTH_SHORT).show();
        pollState(0);
    }

    private void pollState(int tries) {
        menuPoll.postDelayed(() -> {
            String result = "";
            try {
                result = nativeStateResult();
            } catch (UnsatisfiedLinkError ignored) {
            }
            if (result == null || result.isEmpty()) {
                if (tries < 200) {
                    pollState(tries + 1);  // 40 s
                } else {
                    stateOpSlot = 0;
                    stateOpName = "";
                }
                return;
            }
            finishStateOp(result);
            showStateResult(result);
        }, 200);
    }

    /** The asked save or load answered: a save over a named slot gets its name back; an open menu is redrawn. */
    private void finishStateOp(String result) {
        final String keepName = stateOpName;
        final int slot = stateOpSlot;
        stateOpSlot = 0;
        stateOpName = "";
        if (result.startsWith("saved|") && !keepName.isEmpty() && slot != 0) writeStateName(slot, keepName);
        if (stateMenu != null) stateMenu.refresh(SettingsMenu.STATES);  // the menu opened again meanwhile
    }

    /**
     * The runtime's answer ("saved|slot|size|time", "loaded|slot|scene|time", "fail|slot|why"...) as a toast;
     * none for a load that worked.
     */
    private void showStateResult(String result) {
        if (result == null || result.isEmpty()) {
            Toast.makeText(this, Tr.t("Another save or load is still running."), Toast.LENGTH_SHORT).show();
            return;
        }
        final String[] part = result.split("\\|", 4);
        final String kind = part[0];
        final String slot = part.length > 1 ? part[1] : "";
        final String detail = part.length > 2 ? part[2] : "";
        Log.i(TAG, "save state: " + result);
        String text;
        switch (kind) {
            case "saved": text = Tr.t("State saved to slot") + " " + slot + " (" + detail + ")"; break;
            case "loaded": return;
            case "nosave": text = Tr.t("Can't save right now (loading, a movie or the game is saving). Try again in a moment."); break;
            case "noload": text = Tr.t("Can't load here right now. Try again in a battle, a menu or the title screen."); break;
            case "busy": text = Tr.t("Another save or load is still running."); break;
            case "off": text = Tr.t("Save states are off:") + " " + detail; break;
            default: text = Tr.t("Save state failed:") + " " + detail; break;
        }
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }

    /** Settings > System in the game: the game file, updates and the report tools. */
    void systemRows(SettingsMenu rows) {
        final boolean changed = AppFiles.discDifferences(this) != null;
        rows.valueRow(Tr.t("Game File"), changed ? Tr.t("RBSJ08, changed") : "RBSJ08", Tr.t("Change"), () ->
                new Sheet(this, Tr.t("Choose another game file?"), Tr.t("The game closes without saving; it "
                        + "starts again from the new file."))
                        .action(Tr.t("Choose"), null, true, false, () -> toLauncher(LauncherActivity.ACTION_DISC, null))
                        .action(Tr.t("Cancel"), null, false, false, null)
                        .show());
        // The check reads the whole file the game plays from: on the start screen, with the game ended.
        rows.actionRow(Tr.t("Verify Game File"), Tr.t("Checks that your game file is whole and undamaged. Runs on the "
                + "start screen."), Tr.t("Verify"), () ->
                new Sheet(this, Tr.t("Verify the game file?"), Tr.t("The game closes without saving, and the start "
                        + "screen checks the game file (a few minutes)."))
                        .action(Tr.t("Verify"), null, true, false, () -> toLauncher(LauncherActivity.ACTION_VERIFY, null))
                        .action(Tr.t("Cancel"), null, false, false, null)
                        .show());
        // The installed patches and the original Japanese game: switching needs no new install (Utage's row).
        final java.util.List<GamePatch.Info> patches = GamePatch.installedAll(this);
        final String[] patchNames = new String[patches.size() + 1];
        patchNames[0] = Tr.t("None (Japanese)");
        int patchIndex = 0;
        for (int i = 0; i < patches.size(); ++i) {
            patchNames[i + 1] = patches.get(i).name;
            if (patches.get(i).id.equals(settings.activePatch())) patchIndex = i + 1;
        }
        rows.restart(null);
        rows.choiceRow(Tr.t("Translation Patch"), patches.isEmpty()
                        ? Tr.t("None installed: install one with Manage Patches.")
                        : Tr.t("Laid over your game file; a change applies after Restart."),
                patchNames, patchIndex, !patches.isEmpty(),
                which -> settings.setActivePatch(which == 0 ? "" : patches.get(which - 1).id));
        rows.actionRow(Tr.t("Manage Patches"), Tr.t("Install, update or remove patches on the start screen."),
                Tr.t("Open"), () -> new Sheet(this, Tr.t("Go to the patch list?"), Tr.t("The game closes without saving; "
                        + "start it again from the start screen."))
                        .action(Tr.t("Open"), null, true, false, () -> toLauncher(LauncherActivity.ACTION_PATCHES, null))
                        .action(Tr.t("Cancel"), null, false, false, null)
                        .show());
        rows.valueRow(Tr.t("Check for Updates"), Updater.displayVersion(this), Tr.t("Check"),
                () -> toLauncher(LauncherActivity.ACTION_UPDATE, null));
        rows.toggleRow(Tr.t("Auto Update"), BuildConfig.ONLINE_UPDATES ? Tr.t("Update on launch")
                        : Tr.t("Updates are sent by hand for now."),
                settings.autoUpdate(), BuildConfig.ONLINE_UPDATES, on -> settings.setAutoUpdate(on));
        // Save states (experimental): the Save State category in this menu. env.txt's BASARA_SAVESTATE wins.
        final String envStates = DevTools.env("BASARA_SAVESTATE");
        if (envStates != null && !envStates.isEmpty()) {
            rows.valueRow(Tr.t("Save States (Experimental)"), (envStates.equals("0") ? Tr.t("Off") : Tr.t("On"))
                    + " · " + Tr.t("set in env.txt"), null, null);
        } else {
            rows.toggleRow(Tr.t("Save States (Experimental)"), Tr.t("Save the whole game at a moment into one of three "
                            + "slots and load it back, from the pause menu. A test feature: not in LAN games."),
                    settings.saveStates(), on -> {
                        settings.setSaveStates(on);
                        if (rows.sectionsChanged != null) rows.sectionsChanged.run();
                    });
        }
        rows.actionRow(Tr.t("What's New"), Tr.t("What each version brought."), Tr.t("Open"),
                () -> ReleaseNotes.showAll(this));
        rows.reportRows(true);
        rows.valueRow(Tr.t("Credits"), SettingsMenu.CREDITS_LINE, Tr.t("Open"),
                () -> SettingsMenu.showCredits(this));
        rows.actionRow(Tr.t("Project page on GitHub"), LauncherActivity.PROJECT_URL.replace("https://", ""),
                Tr.t("Open"), () -> {
                    try {
                        startActivity(new Intent(Intent.ACTION_VIEW, android.net.Uri.parse(LauncherActivity.PROJECT_URL)));
                    } catch (android.content.ActivityNotFoundException ignored) {
                        // no browser
                    }
                });
    }

    /**
     * "Quit Game": closes the whole app, not just the game. The task (launcher included) leaves the
     * recent apps, the launcher's process ends, and onDestroy ends this one.
     */
    private void quitApp() {
        final android.app.ActivityManager am = getSystemService(android.app.ActivityManager.class);
        // The launcher can sit in a task of its own: every task of the app goes, or it would come back.
        if (am != null) {
            for (android.app.ActivityManager.AppTask task : am.getAppTasks()) {
                task.finishAndRemoveTask();
            }
        }
        if (am != null && am.getRunningAppProcesses() != null) {
            for (android.app.ActivityManager.RunningAppProcessInfo info : am.getRunningAppProcesses()) {
                if (info.pid != Process.myPid() && info.uid == Process.myUid()
                        && info.processName.equals(getPackageName())) {
                    Process.killProcess(info.pid);
                }
            }
        }
        finishAndRemoveTask();
    }

    /** "Leave LAN Game": keep the host's progress, then start the game again on its own. */
    void leaveSession() {
        nativePrepareToLeave();
        restartForSession();  // with the session file gone, the next start is an ordinary one
    }

    /** The name the user gave the phone, else its model. */
    private String deviceName() {
        String name = Settings.Global.getString(getContentResolver(), Settings.Global.DEVICE_NAME);
        if (name == null || name.trim().isEmpty()) {
            name = Build.MODEL;
        }
        return name == null ? "Phone" : name.trim();
    }

    /**
     * Network play: the runtime has written the session (netplay_start.cpp); start the game again in a
     * fresh process. The launcher waits for this one to end, then opens the game, which finds the
     * session and boots into it. Called from the game thread.
     */
    void restartForSession() {
        runOnUiThread(() -> {
            final Intent intent = launcherIntent()
                    .putExtra(LauncherActivity.EXTRA_RESTART_GAME, true)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP);
            startActivity(intent);
            finish();
        });
    }

    @Override
    protected void onDestroy() {
        if (multicastLock != null && multicastLock.isHeld()) {
            multicastLock.release();
        }
        final android.hardware.input.InputManager inputManager = getSystemService(android.hardware.input.InputManager.class);
        if (inputManager != null) inputManager.unregisterInputDeviceListener(loosePadListener);
        super.onDestroy();
        if (isFinishing()) {
            GpuDrivers.endedOnPurpose(this);
            CrashReport.endedOnPurpose(this, Process.myPid());
            // The runtime starts once per process; the next start must get a fresh one.
            Process.killProcess(Process.myPid());
        }
    }

    // --- input ---------------------------------------------------------------------------------

    @Override
    public void onTouchInput(int buttons) {
        touchButtons = buttons;
        pushInput();
    }

    @Override
    public void onTouchSticks(float leftX, float leftY, float rightX, float rightY) {
        if (!nativeReady) return;
        try {
            nativeSetTouchSticks(leftX, leftY, rightX, rightY);
        } catch (UnsatisfiedLinkError e) {
            nativeReady = false;
            Log.e(TAG, "touch input bridge missing from libmain.so", e);
        }
    }

    @Override
    public void onMotion(float tilt, boolean shake) {
        motionTilt = tilt;
        motionShake = shake;
        pushInput();
    }

    private void pushInput() {
        if (!nativeReady) return;
        try {
            nativeSetTouchState(touchButtons, motionShake, motionTilt);
        } catch (UnsatisfiedLinkError e) {
            nativeReady = false;
            Log.e(TAG, "touch input bridge missing from libmain.so", e);
        }
    }

    private void applyControlSettings() {
        touch.setControlsVisible(settings.touchControls());
        touch.setHaptics(settings.haptics());
        touch.setTouchCamera(settings.touchCamera());
        touch.setStyle(TouchControlsView.STYLE_MODERN);  // one look only, from PR #3
        touch.setInvertCamera(settings.invertCamera());
        touch.setCameraSensitivity(settings.touchCameraSensitivity());
        touch.setSwapMode(settings.swapButton());
        if (layoutEditor != null && layoutEditor.isOpen()) return;  // the editor holds unsaved changes
        touch.setOpacity(settings.touchOpacity());
        touch.setFixedStick(settings.fixedStick());
        touch.setLayout(settings.touchLayout());
    }

    /** What the game can change while it runs: picture, upscaler, frame pacing, overlay, cheats. */
    private void applyNativeSettings() {
        if (!nativeReady) return;
        nativeApplyDisplaySettings(settings.aspectMode(), settings.resolutionScale(), settings.showFps(),
                settings.dynamicResolution(), settings.overlayFlags(), settings.frameGraph(),
                settings.thermalControl(), settings.textureFilter());
        nativeApplyCheats(settings.cheatMoney(), settings.cheatMoneyAmount(), settings.cheatMoneySeq(),
                settings.cheatInfiniteHp(), settings.cheatInfiniteBasara(), settings.cheatUnlockAll());
        try {
            nativeSetGeckoCodes(settings.cheatGecko(), settings.geckoIni());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "Gecko bridge missing from libmain.so", e);
        }
        try {
            nativeSetCameraDistance(settings.cameraDistanceFactor());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "camera distance bridge missing from libmain.so", e);
        }
        final boolean topOn = settings.topCamera() != 0;
        try {
            nativeSetTopCameraView(topOn ? settings.topCameraAngle() : 0, topOn ? settings.topCameraDistance() : 0);
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "top-down camera bridge missing from libmain.so", e);
        }
        try {
            nativeSetCameraKeepSkills(settings.cameraKeepSkills());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "camera keep-skills bridge missing from libmain.so", e);
        }
        try {
            nativeSetDisableFog(settings.disableFog());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "fog bridge missing from libmain.so", e);
        }
        try {
            nativeSetReduceEffects(settings.reduceEffects());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "effects bridge missing from libmain.so", e);
        }
        try {
            nativeSetGamepadMap(settings.gamepadMap());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "gamepad map bridge missing from libmain.so", e);
        }
        try {
            nativeSetRumble(settings.rumble());
            nativeSetTouchPlusPad(settings.touchPlusPad());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "rumble bridge missing from libmain.so", e);
        }
        try {
            nativeApplyLiveSettings(settings.fsr(), settings.fpsLock30() ? 2 : settings.frameskip() ? 1 : 0);
            // Only a change: the start's own choice (or env.txt's BASARA_CPU_BOOST) stays otherwise.
            if (sustainedMode() != appliedSustained) {
                appliedSustained = sustainedMode();
                nativeSetSustained(appliedSustained);
            }
            nativeSetVSync(settings.vsync());
        } catch (UnsatisfiedLinkError e) {
            Log.e(TAG, "live settings bridge missing from libmain.so", e);
        }
    }

    /** The touch zoom button and L3: the next Camera Distance, applied at once. */
    @Override
    public void onZoom() {
        final int next = (settings.cameraDistance() + 1) % AppSettings.CAMERA_DISTANCES.length;
        settings.setCameraDistance(next);
        try {
            AppFiles.writeConfig(this, settings);  // the next start begins where the button left it
        } catch (Exception e) {
            Log.e(TAG, "could not save the camera distance", e);
        }
        if (nativeReady) {
            try {
                nativeSetCameraDistance(settings.cameraDistanceFactor());
            } catch (UnsatisfiedLinkError e) {
                Log.e(TAG, "camera distance bridge missing from libmain.so", e);
            }
        }
        // No notice: the camera moving says it, and a toast over the battle at each press gets in the way.
    }

    /** A change in the in-game settings: everything that applies while playing, at once. */
    void applyLiveSettings() {
        settings = new AppSettings(this);
        applyNativeSettings();
        applyDisplayResolution();
        getWindow().setSustainedPerformanceMode(sustainedMode());
        applyControlSettings();
        if (motion != null) {
            motion.stop();
            motion.start(settings.motionTilt(), settings.motionShake());
        }
    }

    void hideSystemBars() {
        SystemBars.hide(getWindow());
    }

    // --- menu ----------------------------------------------------------------------------------

    /** The gear on the touch controls (and the phone's Back, through onBackPressed). */
    @Override
    public void onMenu() {
        openMenu(false);
    }

    /**
     * The in-game menu (PauseMenu), from the phone's Back gesture, the gear on the touch controls or a
     * gamepad (its Back, or Start held): the game pauses while it is open. `byPad`: the gold focus ring
     * starts on Resume.
     */
    private void openMenu(boolean byPad) {
        if (layoutEditor != null && layoutEditor.isOpen()) {
            layoutEditor.save();  // Back while editing: keep what was arranged
            return;
        }
        touch.release();
        final boolean inSession = nativeReady && nativeSessionActive();
        // The game stands still while the menu is open (no backup save: it isn't leaving the screen).
        menuOpen = true;
        setMenuPause(true);
        new PauseMenu(this, inSession, byPad).show();
    }

    /**
     * The menu is open (or the layout editor it opened): the dialogs made now take its look (Ui.launcher),
     * as its confirmations and lists open from it.
     */
    boolean menuOpen() {
        return menuOpen;
    }

    void resumeFromMenu() {
        menuOpen = false;
        setMenuPause(false);
    }
}
