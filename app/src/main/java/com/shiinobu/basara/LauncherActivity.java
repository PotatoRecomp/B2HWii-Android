package com.shiinobu.basara;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.drawable.AdaptiveIconDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.Settings;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.IOException;
import java.util.ArrayDeque;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * The app's entry, turning with the phone: the start screen (Beranda) with the game file's state, Start, and the
 * way into every setting, the save tools, texture mods, the GPU drivers and the logs. A new install
 * first goes through four pages (FirstRunPages): file access, the game file, the settings picked for the
 * phone, and Ready. What must come first still comes first: a Beta that has ended, a required update,
 * file access; the update check runs while the start screen shows, and Start waits for it (5 s at most).
 *
 * The game asks for this screen again for what its own process cannot do: a new game file
 * (ACTION_DISC), the translation patches (ACTION_PATCHES), an update check (ACTION_UPDATE), a save import
 * (ACTION_IMPORT_SAVE) or a restart (EXTRA_RESTART_GAME). All but the new game file and the patches pass
 * through in landscape on a plain page (showTransit) and go back to the game.
 */
public final class LauncherActivity extends Activity {
    private static final int REQUEST_DISC = 1;
    /** Set by GameActivity.restartForSession: open the game again once its old process is gone. */
    static final String EXTRA_RESTART_GAME = "restartGame";
    /** Set by the game's menu: what to do here before going back to it (ACTION_*). */
    static final String EXTRA_ACTION = "action";
    /** Choose another game file: the running game is ended first. */
    static final String ACTION_DISC = "disc";
    /** Translation Patch: install, update or remove patches; the running game is ended first. */
    static final String ACTION_PATCHES = "patches";
    /** Check for updates by hand; the game waits in the background. */
    static final String ACTION_UPDATE = "update";
    /** Verify Game File; the running game is ended first (the check reads the file it plays). */
    static final String ACTION_VERIFY = "verify";
    /** Replace the save with EXTRA_FILE (a backup), or undo the last import when there is none. */
    static final String ACTION_IMPORT_SAVE = "importSave";
    static final String EXTRA_FILE = "file";
    /**
     * "1" when RecompLauncher (recomplauncher.com, an app that installs and updates each port's APK from its
     * releases) opened the app with its Play: it installs every new release itself, so no update check runs, at
     * start or by hand. The game passes it back on each trip here. As Utage 1.0.8.1 does.
     */
    static final String EXTRA_RECOMPLAUNCHER = "RECOMPLAUNCHER";

    static boolean fromRecompLauncher(Intent intent) {
        return intent != null && "1".equals(intent.getStringExtra(EXTRA_RECOMPLAUNCHER));
    }

    static final String PROJECT_URL = "https://github.com/PotatoRecomp/B2HWii-Android";
    /** How long the start waits for the update check before opening the game anyway (no network). */
    private static final int UPDATE_WAIT_MS = 5000;

    AppSettings settings;
    private boolean updating;
    /** An update waiting for the player to allow installs from this app. */
    private Updater.Release waitingUpdate;
    private static final String STATE_WAITING_UPDATE = "waiting_update";
    /** Gone to allow "All files access" for the file browser: open it on the way back. */
    private boolean waitingFileAccess;
    private static final String STATE_WAITING_FILE_ACCESS = "waiting_file_access";
    /** Gone to allow "All files access" before playing (the log goes to /sdcard): carry on on the way back. */
    private boolean waitingPlayAccess;
    private static final String STATE_WAITING_PLAY_ACCESS = "waiting_play_access";
    private static final String STATE_FIRST_RUN_STEP = "first_run_step";
    /** The required "All files access" sheet is on screen. */
    private Sheet accessSheet;

    // The steps before the game (next()).
    private boolean checked;     // the update check is done (or skipped)
    private boolean checkPosted; // the update check was started
    private boolean notesDone;   // What's New was shown, or had nothing new
    private boolean warned;      // the disc and GPU notices were given for this start
    private boolean launched;    // the game was opened: this screen is on its way out
    boolean importing;           // a game file is being unpacked
    /** The player pressed Start: the steps go on into the game (the start screen waits otherwise). */
    private boolean startRequested;
    /** What follows the update check: the next step at start, or back to the game. */
    private Runnable afterCheck;

    private int endedGame;  // the pid endGame just ended
    private final Handler main = new Handler(Looper.getMainLooper());

    // --- screens ---------------------------------------------------------------------------------

    private static final int HOME = 0, FIRST_RUN = 1, SETTINGS = 2, HELP = 3, GPU = 4, TRANSIT = 5, PATCHES = 6, MODS = 7;
    private int screen = -1;
    /** Where Back goes from the page on screen. */
    private final ArrayDeque<Integer> backStack = new ArrayDeque<>();
    private FrameLayout root;
    private FirstRunPages firstRun;
    int firstRunStep = 1;
    private SettingsPage settingsPage, helpPage;
    private GpuDriverPage gpuPage;
    private PatchPage patchPage;
    private ModsPage modsPage;

    // The start screen's live parts (refresh()).
    private TextView statusTitle, statusLine, statusAction;
    private Look.Glyph statusIcon;
    private View statusRing;
    private LinearLayout startButton;
    private TextView startKanji, startLabel;
    private TextView patchLine, patchAction;
    /** The card's Verify Game File row (shown while there is a game) and its line: the last result. */
    private View verifyRow, verifyRule;
    private TextView verifyLine;
    /** A newer version of the patch in use (PatchCatalog.updateFor), once the releases answered; else null. */
    private String patchUpdate;
    private boolean patchChecked;
    // The pass-through page's.
    private TextView transitStatus;
    private TextView transitPlay;
    private View transitHome;
    /** The start screen shows the gamepad's button hints (a controller was connected when it was drawn). */
    private boolean hintsShown;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // The start screen turns with the phone (the manifest's "user"); landscape when the game only passes
        // through here (Restart, update check, save import), so the screen does not turn.
        final Intent start = getIntent();
        final boolean passing = start != null && (start.getBooleanExtra(EXTRA_RESTART_GAME, false)
                || ACTION_UPDATE.equals(start.getStringExtra(EXTRA_ACTION))
                || ACTION_IMPORT_SAVE.equals(start.getStringExtra(EXTRA_ACTION)));
        if (passing) setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        CrashReport.installLauncherHandler(this);
        settings = new AppSettings(this);
        Tr.init(this);
        final boolean lowEnd = DeviceProfile.applyOnce(this, settings);
        // An install that already has the game (an update from before the first-run pages) skips them.
        if (!settings.firstRunDone() && AppFiles.hasGameData(this)) settings.setFirstRunDone();
        if (lowEnd && settings.firstRunDone()) {
            // A new install sees this on its first-run phone page instead.
            addNotice(Look.NOTICE_INFO, Tr.t("Low-End preset on"), Tr.t("This phone now uses the Low-End preset: steadier, a bit blurrier. "
                    + "Undo it in the game's menu: Performance > Preset."), Tr.t("Settings"),
                    () -> openSettings(SettingsMenu.PERFORMANCE));
        }
        getWindow().setStatusBarColor(Look.INK);
        getWindow().setNavigationBarColor(Look.INK);
        root = new FrameLayout(this);
        root.setBackgroundColor(Look.INK);
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            final android.graphics.Insets bars = SystemBars.bars(insets, true);
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom);
            return SystemBars.consumed(insets);
        });
        setContentView(root);
        drawnOrientation = getResources().getConfiguration().orientation;
        firstRunStep = AppFiles.hasFileAccess(this) ? 2 : 1;

        if (savedInstanceState != null) {
            byRecompLauncher = savedInstanceState.getBoolean(STATE_RECOMPLAUNCHER, false);
            // Android 11 ends this process when "Allow from this source" changes.
            waitingUpdate = Updater.Release.from(savedInstanceState.getBundle(STATE_WAITING_UPDATE));
            waitingFileAccess = savedInstanceState.getBoolean(STATE_WAITING_FILE_ACCESS, false);
            waitingPlayAccess = savedInstanceState.getBoolean(STATE_WAITING_PLAY_ACCESS, false);
            firstRunStep = savedInstanceState.getInt(STATE_FIRST_RUN_STEP, firstRunStep);
        }
        if (fromRecompLauncher(start)) byRecompLauncher = true;
        if (passing) showTransit();
        else if (!settings.firstRunDone()) showFirstRun(firstRunStep);
        else showHome();
        if (!handleIntent(getIntent())) main.post(this::next);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        if (fromRecompLauncher(intent)) byRecompLauncher = true;
        handleIntent(intent);
    }

    /** Opened by RecompLauncher (EXTRA_RECOMPLAUNCHER): no update check. */
    private boolean byRecompLauncher;
    private static final String STATE_RECOMPLAUNCHER = "recomplauncher";

    /** What the game asked for (restart, new game file, update check). False: an ordinary start. */
    private boolean handleIntent(Intent intent) {
        if (intent == null) return false;
        if (intent.getBooleanExtra(EXTRA_RESTART_GAME, false)) {
            intent.removeExtra(EXTRA_RESTART_GAME);
            checked = notesDone = warned = true;
            launched = true;
            showTransit();
            showState(Tr.t("Restarting the game…"));
            // The old game process ends as its activity finishes: open the new one once it is gone.
            main.postDelayed(this::openGame, 700);
            return true;
        }
        final String action = intent.getStringExtra(EXTRA_ACTION);
        if (action == null) return false;
        intent.removeExtra(EXTRA_ACTION);
        checked = notesDone = true;
        launched = false;
        startRequested = false;
        if (ACTION_DISC.equals(action)) {
            warned = false;
            endGame();
            followPhone();
            showHome();
            pickDisc();
        } else if (ACTION_PATCHES.equals(action)) {
            warned = false;
            endGame();  // the patch files can't change under a game reading them
            followPhone();
            showHome();
            openPatches();
        } else if (ACTION_IMPORT_SAVE.equals(action)) {
            // The game's process ends first, so it cannot write over the save being put in.
            warned = true;
            showTransit();
            final String path = intent.getStringExtra(EXTRA_FILE);
            final Runnable done = () -> {
                launched = false;
                refresh();  // Play, under the outcome
            };
            launched = true;  // no button while it works
            refresh();
            if (path != null) SaveData.importFile(this, new File(path), this::endGame, done);
            else SaveData.undoLastImport(this, this::endGame, done);
        } else if (ACTION_UPDATE.equals(action)) {
            warned = true;
            showTransit();
            refresh();
            afterCheck = this::launch;
            checkForUpdates(false);
        } else if (ACTION_VERIFY.equals(action)) {
            warned = false;
            endGame();  // it reads the file the game plays from
            followPhone();
            showHome();
            GameCheck.start(this, null);
        }
        return true;
    }

    /**
     * The next thing before the game: each step that has to wait (a sheet, the network, the file
     * browser, the player's Start) calls this again when it is done. Opens the game once nothing is left
     * and the player pressed Start.
     */
    private void next() {
        if (launched || isFinishing()) return;
        refresh();
        if (settings.betaEnded() != null) {
            showBetaEnded();
            return;
        }
        if (requiredUpdate != null) {
            requireUpdate(requiredUpdate);
            return;
        }
        if (!checked && !updating && !checkPosted) {
            // Posted, so a check that answers at once (no online updates) comes back into next() fresh.
            checkPosted = true;
            main.post(this::startCheck);
        }
        if (!settings.firstRunDone()) {
            // The first-run pages ask for file access and the game file themselves.
            if (screen != FIRST_RUN) showFirstRun(firstRunStep);
            return;
        }
        if (!AppFiles.hasFileAccess(this)) {
            if (accessSheet == null && !waitingPlayAccess) requireAccess();
            return;
        }
        if (!notesDone) {
            notesDone = true;
            if (ReleaseNotes.showIfNew(this, settings, this::next)) return;
        }
        if (!startRequested || importing) return;
        if (!checked) return;  // finishCheck comes back here (5 s at most)
        if (!AppFiles.gameReady(this)) {
            // Start without a game: the game file first, then Start again.
            startRequested = false;
            refresh();
            pickDisc();
            return;
        }
        if (!warned) {
            warned = true;
            final Runnable gpuThenPlay = () -> {
                if (!warnOldGpu(this::launch)) launch();
            };
            if (!warnChangedDisc(gpuThenPlay)) gpuThenPlay.run();
            return;
        }
        launch();
    }

    /** The update check at start, quiet unless there is news; the start goes on without it after 5 s. */
    private void startCheck() {
        if (checked || updating || isFinishing()) return;
        afterCheck = () -> {
            checked = true;
            next();
        };
        checkForUpdates(true);
        // No answer in time (no network): play now, the next start checks again.
        main.postDelayed(() -> {
            if (!checked && updating) finishCheck();
        }, UPDATE_WAIT_MS);
    }

    /** Start (the button, or START on a gamepad): into the game once the steps before it are done. */
    void requestStart() {
        if (launched || importing || patchBusy() || (modsPage != null && modsPage.busy())) return;
        if (!AppFiles.gameReady(this)) {
            pickDisc();
            return;
        }
        startRequested = true;
        warned = false;  // the notices are said once per disc and GPU anyway (warnChangedDisc, warnOldGpu)
        next();
    }

    /** A notice before playing was put away: the start screen again, Start not pressed. */
    private void cancelStart() {
        startRequested = false;
        refresh();
    }

    /** The mods' layer is being built before the game (ModsPage.prepare). */
    private boolean preparingMods;

    /** Into the game; this screen goes. The ticked mods' layer is built first when it isn't made yet. */
    private void launch() {
        if (launched || preparingMods) return;
        preparingMods = true;
        ModsPage.prepare(this, settings, () -> {
            preparingMods = false;
            launchNow();
        });
    }

    private void launchNow() {
        if (launched || isFinishing()) return;
        launched = true;
        refresh();
        showState(Tr.t("Starting…"));
        openGame();
    }

    private void openGame() {
        // A game waiting in the background comes back; otherwise a new one starts.
        final Intent game = new Intent(this, GameActivity.class).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
        if (byRecompLauncher) game.putExtra(EXTRA_RECOMPLAUNCHER, "1");  // the game hands it back on its trips here
        startActivity(game);
        finish();
        overridePendingTransition(0, 0);
    }

    // --- screens: the start screen, the first-run pages, settings, help, GPU drivers ---------------

    private void setScreen(int which, View view) {
        screen = which;
        if (which != HOME) clearHomeViews();
        if (which != TRANSIT) {
            transitStatus = null;
            transitPlay = null;
            transitHome = null;
        }
        root.removeAllViews();
        // On a landscape screen the one-column pages keep a readable width, centred (settings use two panes).
        final boolean capped = which == FIRST_RUN || which == HELP || which == GPU || which == PATCHES || which == MODS;
        root.addView(capped ? new Capped(this, view, dp(PAGE_MAX_DP)) : view, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        pageView = view;
        root.requestApplyInsets();
    }

    /** The launcher turns with the phone again (after the game passed through in landscape). */
    private void followPhone() {
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_USER);
    }

    /** The orientation the screens were drawn for. */
    private int drawnOrientation;

    /**
     * The phone turned (the activity is kept, see the manifest's configChanges): the start screen and
     * settings, laid out by orientation, are drawn again; the one-column pages follow by themselves.
     */
    @Override
    public void onConfigurationChanged(android.content.res.Configuration config) {
        super.onConfigurationChanged(config);
        if (config.orientation == drawnOrientation) return;
        drawnOrientation = config.orientation;
        if (screen == HOME && !launched) {
            setScreen(HOME, homePage());
            refresh();
        } else if (screen == SETTINGS && settingsPage != null) {
            settingsPage = settingsPage.turned();
            setScreen(SETTINGS, settingsPage.view());
        } else if (screen == FIRST_RUN && firstRun != null) {
            showFirstRun(firstRunStep);
        }
    }

    /** The widest a one-column page grows. */
    private static final int PAGE_MAX_DP = 720;
    /** The page on screen (inside its Capped, if any). */
    private View pageView;

    /** A page no wider than `max`, centred in the screen's width. */
    private static final class Capped extends ViewGroup {
        private final int max;

        Capped(Context context, View child, int max) {
            super(context);
            this.max = max;
            addView(child);
        }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            final int width = MeasureSpec.getSize(widthSpec), height = MeasureSpec.getSize(heightSpec);
            getChildAt(0).measure(MeasureSpec.makeMeasureSpec(Math.min(width, max), MeasureSpec.EXACTLY),
                    MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY));
            setMeasuredDimension(width, height);
        }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b) {
            final View child = getChildAt(0);
            final int left = (r - l - child.getMeasuredWidth()) / 2;
            child.layout(left, 0, left + child.getMeasuredWidth(), child.getMeasuredHeight());
        }
    }

    private void clearHomeViews() {
        statusTitle = statusLine = statusAction = null;
        statusIcon = null;
        statusRing = null;
        startButton = null;
        startKanji = startLabel = null;
        patchLine = patchAction = null;
    }

    /** A page reached from another one: Back returns there. */
    private void open(int which, View view) {
        if (screen >= 0 && screen != which) backStack.push(screen);
        setScreen(which, view);
    }

    void showHome() {
        backStack.clear();
        settingsPage = helpPage = null;
        gpuPage = null;
        patchPage = null;
        modsPage = null;
        setScreen(HOME, homePage());
        refresh();
        checkPatchUpdate();
        // A gamepad lands on Start first.
        if (startButton != null) startButton.post(() -> {
            if (startButton != null && screen == HOME) startButton.requestFocus();
        });
    }

    void showFirstRun(int step) {
        final int to = Math.max(1, Math.min(4, step));
        // The same page drawn again (a choice changed): it keeps its scroll and a gamepad's place.
        final boolean same = screen == FIRST_RUN && firstRunStep == to && root.getChildCount() > 0;
        final int[] focus = same ? Look.focusPath(root) : null;
        final int scrollY = same && pageView != null ? pageView.getScrollY() : 0;
        firstRunStep = to;
        backStack.clear();
        if (firstRun == null) firstRun = new FirstRunPages(this);
        setScreen(FIRST_RUN, firstRun.page(firstRunStep));
        if (same) {
            final View shown = pageView;
            shown.post(() -> shown.scrollTo(0, scrollY));
            Look.restoreFocus(root, focus);
        }
    }

    /** The first-run page `step` is on screen. */
    boolean showingFirstRun(int step) {
        return screen == FIRST_RUN && firstRunStep == step;
    }

    /** The first-run pages are done: Ready's Start (`play`) or "Start screen". */
    void finishFirstRun(boolean play) {
        settings.setFirstRunDone();
        ReleaseNotes.markSeen(this, settings);
        notesDone = true;
        firstRun = null;
        showHome();
        if (play) requestStart();
        else next();
    }

    /** Settings on `section`, or on the list of categories when it is below 0. */
    void openSettings(int section) {
        settingsPage = new SettingsPage(this, section, false, this::launcherSystemRows, this::onBackPressed);
        open(SETTINGS, settingsPage.view());
    }

    /** A settings page drew itself again (a new language): it goes on screen in place of the old one. */
    void replaceSettingsView(SettingsPage page) {
        if (page == settingsPage && screen == SETTINGS) setScreen(SETTINGS, page.view());
        else if (page == helpPage && screen == HELP) setScreen(HELP, page.view());
    }

    void openHelp() {
        helpPage = new SettingsPage(this, SettingsMenu.SYSTEM, true, this::helpRows, this::onBackPressed);
        open(HELP, helpPage.view());
    }

    void openGpuDrivers() {
        gpuPage = new GpuDriverPage(this, this::onBackPressed);
        open(GPU, gpuPage.view());
    }

    void openPatches() {
        patchPage = new PatchPage(this, this::onBackPressed);
        open(PATCHES, patchPage.view());
    }

    void openMods() {
        modsPage = new ModsPage(this, this::onBackPressed);
        open(MODS, modsPage.view());
    }

    /** A patch is being downloaded, installed or removed: the game waits. */
    private boolean patchBusy() {
        return patchPage != null && patchPage.busy();
    }

    /** The plain page a pass-through from the game shows (landscape): the title, the state, Play when needed. */
    private void showTransit() {
        if (screen == TRANSIT) return;
        final LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setGravity(Gravity.CENTER);
        page.setPadding(dp(24), dp(24), dp(24), dp(24));
        final TextView eyebrow = Look.kanji(this, "戦国BASARA2 英雄外伝", 13, Look.GOLD, false);
        eyebrow.setLetterSpacing(0.3f);
        eyebrow.setGravity(Gravity.CENTER);
        page.addView(eyebrow, Ui.matchWidth(0));
        final TextView title = Look.heading(this, "Sengoku BASARA 2 Heroes", 24);
        title.setGravity(Gravity.CENTER);
        page.addView(title, Ui.matchWidth(dp(4)));
        transitStatus = Look.text(this, "", 14, Look.TEXT2);
        transitStatus.setGravity(Gravity.CENTER);
        page.addView(transitStatus, Ui.matchWidth(dp(18)));
        transitPlay = Look.primary(this, Tr.t("Play"), v -> onTransitPlay());
        final LinearLayout.LayoutParams playParams = new LinearLayout.LayoutParams(dp(260), ViewGroup.LayoutParams.WRAP_CONTENT);
        playParams.topMargin = dp(18);
        page.addView(transitPlay, playParams);
        transitHome = Look.link(this, Tr.t("Start screen"), v -> {
            followPhone();
            showHome();
            next();
        });
        page.addView(transitHome);
        transitPlay.setVisibility(View.GONE);
        transitHome.setVisibility(View.GONE);
        final ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.addView(page);
        setScreen(TRANSIT, scroll);
    }

    /** The pass-through page's button: back into the game, or a game file when there is none. */
    private void onTransitPlay() {
        if (importing) return;
        if (AppFiles.gameReady(this)) {
            warned = true;  // the notices were given; the player chose to go on
            launched = false;
            startRequested = true;
            next();
        } else {
            followPhone();
            showHome();
            pickDisc();
        }
    }

    @Override
    public void onBackPressed() {
        // A settings category's rows go back to the list first (a phone).
        if (screen == SETTINGS && settingsPage != null && settingsPage.onBack()) return;
        if (screen == FIRST_RUN && firstRunStep > 1) {
            showFirstRun(firstRunStep - 1);
            return;
        }
        if (!backStack.isEmpty()) {
            final int to = backStack.pop();
            if (to == SETTINGS && settingsPage != null) {
                settingsPage.redraw();  // a driver chosen on the GPU page shows in Graphics
                setScreen(SETTINGS, settingsPage.view());
            } else if (to == HELP && helpPage != null) {
                helpPage.redraw();
                setScreen(HELP, helpPage.view());
            } else if (to == GPU && gpuPage != null) {
                gpuPage.refresh();
                setScreen(GPU, gpuPage.view());
            } else if (to == MODS && modsPage != null) {
                modsPage.reload();
                setScreen(MODS, modsPage.view());
            } else {
                showHome();
            }
            return;
        }
        if (screen != HOME && screen != FIRST_RUN && screen != TRANSIT) {
            showHome();
            return;
        }
        super.onBackPressed();
    }

    /** START on a gamepad starts; L1 and R1 switch the settings category. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        final int code = event.getKeyCode();
        if (code == KeyEvent.KEYCODE_BUTTON_START) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
                if (screen == HOME) requestStart();
                else if (screen == FIRST_RUN && firstRunStep == 4) finishFirstRun(true);
            }
            return true;
        }
        if ((code == KeyEvent.KEYCODE_BUTTON_L1 || code == KeyEvent.KEYCODE_BUTTON_R1)
                && screen == SETTINGS && settingsPage != null) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) settingsPage.step(code == KeyEvent.KEYCODE_BUTTON_R1 ? 1 : -1);
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    // --- the start screen ------------------------------------------------------------------------

    /** The key art: the icon's Masamune and Yukimura on the panel colour, their kanji faint behind. */
    private View banner(int heightDp) {
        final FrameLayout banner = new FrameLayout(this);
        banner.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[] {Look.PANEL_HI, 0xFF140F0D}));
        final TextView blue = Look.kanji(this, "蒼", Math.max(80, heightDp * 0.55f), Look.BLUE, true);
        blue.setAlpha(0.35f);
        final FrameLayout.LayoutParams blueParams = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.START | Gravity.CENTER_VERTICAL);
        blueParams.leftMargin = dp(8);
        banner.addView(blue, blueParams);
        final TextView red = Look.kanji(this, "紅", Math.max(80, heightDp * 0.55f), Look.CRIMSON, true);
        red.setAlpha(0.5f);
        final FrameLayout.LayoutParams redParams = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.END | Gravity.CENTER_VERTICAL);
        redParams.rightMargin = dp(8);
        banner.addView(red, redParams);
        final int art = dp(heightDp - 36);
        banner.addView(new Art(this), new FrameLayout.LayoutParams(art, art, Gravity.CENTER));
        banner.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        return banner;
    }

    /**
     * The launcher icon's picture, cut to its rounded square: the adaptive icon's foreground holds it in
     * the middle two thirds (the 72 dp safe zone of 108), with a blurred copy round it that stays out.
     */
    private static final class Art extends View {
        private final Drawable art;
        private final boolean adaptive;
        private final Path clip = new Path();
        private final Paint edge = new Paint(Paint.ANTI_ALIAS_FLAG);

        Art(Context context) {
            super(context);
            Drawable icon;
            try {
                icon = context.getPackageManager().getApplicationIcon(context.getApplicationInfo());
            } catch (RuntimeException e) {
                icon = null;
            }
            adaptive = icon instanceof AdaptiveIconDrawable;
            art = adaptive ? ((AdaptiveIconDrawable) icon).getForeground() : icon;
            edge.setStyle(Paint.Style.STROKE);
            edge.setStrokeWidth(Math.max(1, Look.dp(context, 1)));
            edge.setColor(Look.GOLD);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            if (art == null) return;
            final float size = Math.min(getWidth(), getHeight());
            final float left = (getWidth() - size) / 2, top = (getHeight() - size) / 2, r = size * 0.16f;
            clip.reset();
            clip.addRoundRect(left, top, left + size, top + size, r, r, Path.Direction.CW);
            canvas.save();
            canvas.clipPath(clip);
            if (adaptive) {
                final float out = size / 4;  // the whole foreground is 1.5 times the safe zone
                art.setBounds(Math.round(left - out), Math.round(top - out), Math.round(left + size + out),
                        Math.round(top + size + out));
            } else {
                art.setBounds(Math.round(left), Math.round(top), Math.round(left + size), Math.round(top + size));
            }
            art.draw(canvas);
            canvas.restore();
            canvas.drawPath(clip, edge);
        }
    }

    /**
     * The start screen (docs-ui/DESIGN.md §2): the key art, the title, any notice, one card with the game
     * file and the translation patch, the four pages as tiles and the links, all scrolling; START pinned in
     * a bar at the bottom, so it is always in reach and nothing (a toast, a short screen) hides it. On a
     * landscape screen (homeLandscape) the art, the title and START make a column on the left.
     */
    private View homePage() {
        final android.util.DisplayMetrics metrics = getResources().getDisplayMetrics();
        final int screenDp = Math.round(metrics.heightPixels / metrics.density);
        if (metrics.widthPixels > metrics.heightPixels) return homeLandscape(screenDp);
        final LinearLayout outer = new LinearLayout(this);
        outer.setOrientation(LinearLayout.VERTICAL);

        final LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        final int bannerDp = Math.max(120, Math.min(200, Math.round(screenDp * 0.22f)));
        page.addView(banner(bannerDp), new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(bannerDp)));
        final View crimson = new View(this);
        crimson.setBackgroundColor(Look.CRIMSON);
        page.addView(crimson, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(3)));
        page.addView(Look.rule(this, Look.GOLD));

        final LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(20), dp(16), dp(20), dp(8));
        page.addView(body, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        addHomeTitle(body, 26);
        addHomeBody(body);

        outer.addView(homeScroll(page), new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        outer.addView(startBar(), Ui.matchWidth(0));
        return outer;
    }

    /**
     * The start screen on a landscape screen: the key art, the title and START in a column on the left;
     * the notices, the game card, the tiles and the links scrolling on the right.
     */
    private View homeLandscape(int screenDp) {
        final android.util.DisplayMetrics metrics = getResources().getDisplayMetrics();
        final int widthDp = Math.round(metrics.widthPixels / metrics.density);
        final int sideDp = Math.max(280, Math.min(420, Math.round(widthDp * 0.4f)));
        final LinearLayout outer = new LinearLayout(this);
        outer.setOrientation(LinearLayout.HORIZONTAL);

        final LinearLayout side = new LinearLayout(this);
        side.setOrientation(LinearLayout.VERTICAL);
        side.setBackgroundColor(Look.PANEL_LOW);
        final LinearLayout bar = startBar();  // first: it knows whether the pad hints take room
        final LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.VERTICAL);
        // The art takes what the title, START and the status bar leave (a short screen scrolls the title).
        final int bannerDp = Math.max(96, Math.min(200, screenDp - (hintsShown ? 250 : 215)));
        top.addView(banner(bannerDp), new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(bannerDp)));
        final View crimson = new View(this);
        crimson.setBackgroundColor(Look.CRIMSON);
        top.addView(crimson, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(3)));
        top.addView(Look.rule(this, Look.GOLD));
        final LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(LinearLayout.VERTICAL);
        titles.setPadding(dp(20), dp(12), dp(20), dp(4));
        addHomeTitle(titles, 22);
        top.addView(titles, Ui.matchWidth(0));
        side.addView(homeScroll(top), new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        side.addView(bar, Ui.matchWidth(0));
        outer.addView(side, new LinearLayout.LayoutParams(dp(sideDp), ViewGroup.LayoutParams.MATCH_PARENT));

        final View edge = new View(this);
        edge.setBackgroundColor(Look.BORDER);
        outer.addView(edge, new LinearLayout.LayoutParams(Math.max(1, dp(1)), ViewGroup.LayoutParams.MATCH_PARENT));

        final LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(20), dp(2), dp(20), dp(8));
        addHomeBody(body);
        outer.addView(homeScroll(body), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        return outer;
    }

    /** The eyebrow, the title at `titleSp` and the version. */
    private void addHomeTitle(LinearLayout to, int titleSp) {
        final TextView eyebrow = Look.kanji(this, "戦国BASARA2 英雄外伝", 12, Look.GOLD, false);
        eyebrow.setLetterSpacing(0.3f);
        to.addView(eyebrow);
        final TextView title = Look.heading(this, "Sengoku BASARA 2 Heroes", titleSp);
        to.addView(title, Ui.matchWidth(dp(2)));
        to.addView(Look.text(this, Tr.t("Version ") + versionText(), 12, Look.MUTED), Ui.matchWidth(dp(4)));
    }

    /** The notices, the game card, the four tiles and the links (at the bottom of a tall screen). */
    private void addHomeBody(LinearLayout body) {
        noticeBox = new LinearLayout(this);
        noticeBox.setOrientation(LinearLayout.VERTICAL);
        body.addView(noticeBox, Ui.matchWidth(0));
        renderNotices();

        body.addView(gameCard(), Ui.matchWidth(dp(16)));

        final TextView more = Look.label(this, Tr.t("More options"));
        body.addView(more, Ui.matchWidth(dp(20)));
        body.addView(Look.equalRow(this, 10,
                Look.tile(this, Look.Glyph.SLIDERS, Look.GOLD, Tr.t("Settings"), Tr.t("Graphics, controls and more"),
                        v -> openSettings(-1)),
                Look.tile(this, Look.Glyph.SAVE, Look.GOLD, Tr.t("Save Data"), Tr.t("Back up and import"),
                        v -> openSettings(SettingsMenu.SAVE_DATA))), Ui.matchWidth(dp(8)));
        body.addView(Look.equalRow(this, 10,
                Look.tile(this, Look.Glyph.IMAGE, Look.GOLD, Tr.t("Textures and Mods"), Tr.t("Mods and texture packs"),
                        v -> openMods()),
                Look.tile(this, Look.Glyph.LOG, Look.GOLD, Tr.t("Help and Log"), Tr.t("Send a problem log"),
                        v -> openHelp())), Ui.matchWidth(dp(10)));

        // The links sit at the bottom of a tall screen and scroll on a short one.
        body.addView(new View(this), new LinearLayout.LayoutParams(1, 0, 1f));
        final LinearLayout links = new LinearLayout(this);
        links.setGravity(Gravity.CENTER);
        links.addView(Look.link(this, Tr.t("Check for updates"), v -> checkByHand()));
        links.addView(Look.link(this, Tr.t("What's New"), v -> ReleaseNotes.showAll(this)));
        links.addView(Look.link(this, Tr.t("Credits"), v -> SettingsMenu.showCredits(this)));
        body.addView(links, Ui.matchWidth(dp(12)));
    }

    /** `content` scrolling, filling the height, with a faded edge instead of a bar. */
    private ScrollView homeScroll(View content) {
        final ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setVerticalFadingEdgeEnabled(true);
        scroll.setFadingEdgeLength(dp(24));
        scroll.addView(content);
        return scroll;
    }

    /** The bar under the start screen: START, and the pad's buttons while one is connected. */
    private LinearLayout startBar() {
        final LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.VERTICAL);
        bar.setPadding(dp(20), dp(10), dp(20), dp(12));
        bar.setBackground(Look.topEdge(this, Look.INK, Look.BORDER));
        bar.addView(startButton(), new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(60)));
        hintsShown = Look.controllerConnected();
        if (hintsShown) {
            final LinearLayout hints = new LinearLayout(this);
            hints.setGravity(Gravity.CENTER);
            // The letters on the pad in hand (PadLayout): a Nintendo pad chooses with B, at the bottom.
            final int labels = PadLayout.current(this);
            final String[][] keys = {{PadLayout.confirm(labels), Tr.t("Choose")}, {PadLayout.back(labels), Tr.t("Back")},
                    {"START", Tr.t("Play")}};
            for (String[] key : keys) {
                final LinearLayout hint = Look.padHint(this, key[0], key[1]);
                final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                params.leftMargin = params.rightMargin = dp(9);
                hints.addView(hint, params);
            }
            bar.addView(hints, Ui.matchWidth(dp(8)));
        }
        return bar;
    }

    /** A message for the start screen, shown as a notice under the title until it is closed (no toast). */
    private static final class Notice {
        final int kind;
        final String title, detail, action;
        final Runnable run;

        Notice(int kind, String title, String detail, String action, Runnable run) {
            this.kind = kind;
            this.title = title;
            this.detail = detail;
            this.action = action;
            this.run = run;
        }
    }

    private final java.util.List<Notice> notices = new java.util.ArrayList<>();
    private LinearLayout noticeBox;

    /** Shows `notice` on the start screen (once: the same title again replaces the older one). */
    void addNotice(int kind, String title, String detail, String action, Runnable run) {
        for (int i = notices.size() - 1; i >= 0; --i) {
            if (notices.get(i).title.equals(title)) notices.remove(i);
        }
        notices.add(new Notice(kind, title, detail, action, run));
        renderNotices();
    }

    private void renderNotices() {
        if (noticeBox == null) return;
        noticeBox.removeAllViews();
        for (Notice n : notices) {
            final Notice shown = n;
            noticeBox.addView(Look.notice(this, n.kind, n.title, n.detail, n.action, n.run, () -> {
                notices.remove(shown);
                renderNotices();
            }), Ui.matchWidth(dp(12)));
        }
    }

    /** The game ended on a file it couldn't read (DamagedFile): which, what to do, and Verify Game File. */
    private void showDamage(DamagedFile.Damage damage) {
        android.util.Log.w("Basara", "damaged game file: " + damage.file + "\n" + DamagedFile.detail(damage));
        final Sheet sheet = new Sheet(this, Tr.t("A game file is damaged"), DamagedFile.body(damage));
        if (damage.source == DamagedFile.Source.MOD) {
            sheet.action(Tr.t("Textures and Mods"), null, true, false, this::openMods);
        } else {
            sheet.action(Tr.t("Verify Game File"), Tr.t("Checks the whole game file and says what is wrong"), true, false,
                    () -> GameCheck.start(this, null));
            if (damage.source == DamagedFile.Source.PATCH) {
                sheet.action(Tr.t("Manage Patches"), null, false, false, this::openPatches);
            } else {
                sheet.action(Tr.t("Choose Game File"), null, false, false, this::pickDisc);
            }
        }
        sheet.action(Tr.t("Close"), null, false, false, null);
        sheet.show();
    }

    /** "low memory → /storage/emulated/0/Basara2Heroes/…/last_crash.txt": the cause and the report, in two lines. */
    private void noticeCrash(String crash) {
        final int arrow = crash.indexOf(" → ");
        final String cause = arrow > 0 ? crash.substring(0, arrow) : crash;
        final String report = arrow > 0 ? crash.substring(arrow + 3).replace("/storage/emulated/0/", "") : null;
        addNotice(Look.NOTICE_WARNING, Tr.t("The game closed unexpectedly"),
                Tr.t("Cause: ") + Tr.t(cause) + (report != null ? "\n" + Tr.t("Report: ") + report : ""),
                AppFiles.hasFileAccess(this) ? Tr.t("Share Log") : null, () -> LogShare.show(this));
    }

    /**
     * The game file and the translation patch in one card, each row the button to change it: the state in
     * a ring (ready, missing, broken, loading), the name and a line, and what a tap does.
     */
    private View gameCard() {
        final LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(Look.box(this, Look.PANEL, Look.BORDER));
        card.setPadding(dp(1), dp(1), dp(1), dp(1));

        final LinearLayout game = cardRow();
        final FrameLayout ring = new FrameLayout(this);
        statusRing = ring;
        statusIcon = new Look.Glyph(this, Look.Glyph.CHECK, Look.OK, 2.5f);
        ring.addView(statusIcon, new FrameLayout.LayoutParams(dp(16), dp(16), Gravity.CENTER));
        game.addView(ring, new LinearLayout.LayoutParams(dp(32), dp(32)));
        final LinearLayout words = new LinearLayout(this);
        words.setOrientation(LinearLayout.VERTICAL);
        statusTitle = Look.bold(this, "", 15, Look.WASHI);
        words.addView(statusTitle);
        statusLine = Look.text(this, "", 12, Look.MUTED);
        statusLine.setMaxLines(2);
        statusLine.setEllipsize(android.text.TextUtils.TruncateAt.END);
        words.addView(statusLine);
        game.addView(words, cardWords());
        statusAction = cardAction();
        game.addView(statusAction);
        card.addView(Look.focusable(game, v -> {
            if (!importing) pickDisc();
        }), Ui.matchWidth(0));

        final View rule = Look.rule(this, Look.RULE);
        ((LinearLayout.LayoutParams) rule.getLayoutParams()).leftMargin = dp(60);
        card.addView(rule);

        final LinearLayout patch = cardRow();
        final FrameLayout mark = new FrameLayout(this);
        mark.addView(new Look.Glyph(this, Look.Glyph.LANGUAGE, Look.GOLD, 1.75f),
                new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER));
        patch.addView(mark, new LinearLayout.LayoutParams(dp(32), dp(32)));
        final LinearLayout patchWords = new LinearLayout(this);
        patchWords.setOrientation(LinearLayout.VERTICAL);
        patchWords.addView(Look.bold(this, Tr.t("Translation Patch"), 15, Look.WASHI));
        patchLine = Look.text(this, "", 12, Look.MUTED);
        patchLine.setMaxLines(2);
        patchLine.setEllipsize(android.text.TextUtils.TruncateAt.END);
        patchWords.addView(patchLine);
        patch.addView(patchWords, cardWords());
        patchAction = cardAction();
        patch.addView(patchAction);
        card.addView(Look.focusable(patch, v -> {
            if (!importing) openPatches();
        }), Ui.matchWidth(0));

        // Verify Game File: whether the game file (and the patch) is whole and undamaged, its last result under it.
        verifyRule = Look.rule(this, Look.RULE);
        ((LinearLayout.LayoutParams) verifyRule.getLayoutParams()).leftMargin = dp(60);
        card.addView(verifyRule);
        final LinearLayout check = cardRow();
        final FrameLayout disc = new FrameLayout(this);
        disc.addView(new Look.Glyph(this, Look.Glyph.DISC, Look.GOLD, 1.75f),
                new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER));
        check.addView(disc, new LinearLayout.LayoutParams(dp(32), dp(32)));
        final LinearLayout checkWords = new LinearLayout(this);
        checkWords.setOrientation(LinearLayout.VERTICAL);
        checkWords.addView(Look.bold(this, Tr.t("Verify Game File"), 15, Look.WASHI));
        verifyLine = Look.text(this, "", 12, Look.MUTED);
        verifyLine.setMaxLines(2);
        verifyLine.setEllipsize(android.text.TextUtils.TruncateAt.END);
        checkWords.addView(verifyLine);
        check.addView(checkWords, cardWords());
        final TextView checkAction = cardAction();
        checkAction.setText(Tr.t("Verify"));
        check.addView(checkAction);
        verifyRow = Look.focusable(check, v -> {
            if (!importing) GameCheck.start(this, null);
        });
        card.addView(verifyRow, Ui.matchWidth(0));
        return card;
    }

    private LinearLayout cardRow() {
        final LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(64));
        row.setPadding(dp(14), dp(10), dp(10), dp(10));
        row.setBackground(Look.touch(this, Look.PANEL, 0));
        return row;
    }

    private LinearLayout.LayoutParams cardWords() {
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        params.leftMargin = dp(14);
        params.rightMargin = dp(8);
        return params;
    }

    /** What a tap on a card row does ("Change"), drawn as a small gold-edged button; the row takes the tap. */
    private TextView cardAction() {
        final TextView action = Look.bold(this, "", 12, Look.GOLD_LIGHT);
        action.setGravity(Gravity.CENTER);
        action.setSingleLine(true);
        action.setPadding(dp(12), 0, dp(12), 0);
        action.setMinWidth(dp(64));
        action.setBackground(Look.box(this, android.graphics.Color.TRANSPARENT, Look.GOLD_DIM));
        action.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(32)));
        action.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        return action;
    }

    /**
     * Once per start screen, when a patch is in use: whether the releases (or the phone) have a newer one,
     * for the patch card. The patch page lists the rest.
     */
    private void checkPatchUpdate() {
        final String id = settings.activePatch();
        if (patchChecked || GamePatch.installed(this, id) == null) return;
        patchChecked = true;
        new Thread(() -> {
            String update = null;
            try {
                update = PatchCatalog.updateFor(this, id, PatchCatalog.fetchOnline(false));
            } catch (IOException | RuntimeException e) {
                android.util.Log.w("Basara", "patch update check", e);
            }
            final String found = update;
            main.post(() -> {
                patchUpdate = found;
                refresh();
            });
        }, "patch-update-check").start();
    }

    /** 出陣 START: the crimson button with the gold edge, the one thing to press here. */
    private View startButton() {
        final LinearLayout button = new LinearLayout(this);
        startButton = button;
        button.setGravity(Gravity.CENTER);
        button.setBackground(Look.touch(this, Look.CRIMSON, Look.GOLD));
        startKanji = Look.kanji(this, "出陣", 28, Look.GOLD_LIGHT, true);
        button.addView(startKanji);
        startLabel = Look.bold(this, "", 18, Look.WASHI);
        startLabel.setLetterSpacing(0.08f);
        startLabel.setSingleLine(true);
        startLabel.setEllipsize(android.text.TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams labelParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        labelParams.leftMargin = dp(14);
        button.addView(startLabel, labelParams);
        return Look.focusable(button, v -> requestStart());
    }

    /** "Check for updates" on the start screen and in System: by hand, with an answer either way. */
    void checkByHand() {
        if (updating) {
            Toast.makeText(this, Tr.t("Checking for updates…"), Toast.LENGTH_SHORT).show();
            return;
        }
        // It answers for the start too: Start does not wait for a second check after it.
        afterCheck = () -> {
            checked = true;
            refresh();
        };
        checkForUpdates(false);
    }

    void showState(String text) {
        if (screen == TRANSIT && transitStatus != null) transitStatus.setText(text);
        else if (statusLine != null) statusLine.setText(text);
    }

    /** The start screen's card and Start, the pass-through page's line and button, the file page's state. */
    void refresh() {
        final boolean present = AppFiles.hasGameData(this);
        final String problem = present ? AppFiles.gameProblem(this) : null;
        final boolean ready = present && problem == null;
        if (screen == TRANSIT && transitStatus != null) {
            if (importing) transitStatus.setText(Tr.t("Loading your game…"));
            else if (!present) transitStatus.setText(Tr.t("No game file yet"));
            else if (problem != null) transitStatus.setText(Tr.t("The game can't be played. ") + problem);
            else if (updating) transitStatus.setText(Tr.t("Checking for updates…"));
            else transitStatus.setText("RBSJ08 • " + Tr.t("Ready to play"));
            // Shown only when the player has to act: no game, or a notice was put away.
            final boolean act = !importing && !updating && !launched && (!ready || warned);
            transitPlay.setVisibility(act ? View.VISIBLE : View.GONE);
            transitHome.setVisibility(act ? View.VISIBLE : View.GONE);
            transitPlay.setText(ready ? Tr.t("Play") : Tr.t("Choose Game File"));
            return;
        }
        if (screen == FIRST_RUN && firstRun != null) {
            firstRun.refresh();
            return;
        }
        if (screen != HOME || statusTitle == null) return;
        if (importing) {
            status(Look.Glyph.DOTS, Look.GOLD, Tr.t("Loading your game…"), Tr.t("Keep the app open until it is done."), null);
        } else if (!present) {
            status(Look.Glyph.ALERT, Look.GOLD, Tr.t("No game file yet"),
                    Tr.t("Your own ISO or RVZ of the game (Japan, RBSJ08)."), Tr.t("Choose"));
        } else if (problem != null) {
            status(Look.Glyph.FAILED, Look.ERROR, Tr.t("The game can't be played"), problem, Tr.t("Change"));
        } else {
            final GpuDrivers.Driver driver = GpuDrivers.find(this, settings.gpuDriver());
            final String disc = AppFiles.discDifferences(this) != null ? Tr.t("RBSJ08, changed") : "RBSJ08";
            status(Look.Glyph.CHECK, Look.OK, Tr.t("Ready to play"), disc + " · " + Tr.t("driver: ")
                    + (driver != null ? driver.label() : Tr.t("System")), Tr.t("Change"));
        }
        if (patchLine != null) {
            final GamePatch.Info patch = GamePatch.installed(this, settings.activePatch());
            final boolean update = patch != null && patchUpdate != null && Updater.isNewer(patchUpdate, patch.version);
            patchLine.setText(patch == null ? Tr.t("None: the original Japanese game")
                    : GamePatch.label(patch) + (update ? Tr.t(" · update ") + patchUpdate + Tr.t(" available") : ""));
            patchLine.setTextColor(update ? Look.GOLD_LIGHT : Look.MUTED);
            patchAction.setText(update ? Tr.t("Update") : patch != null ? Tr.t("Change") : Tr.t("Install"));
        }
        if (verifyRow != null) {
            final int shown = present && !importing ? View.VISIBLE : View.GONE;
            verifyRow.setVisibility(shown);
            verifyRule.setVisibility(shown);
            final String last = shown == View.VISIBLE ? GameCheck.lastLine(this) : null;
            verifyLine.setText(last != null ? last : Tr.t("Checks that it is whole and undamaged"));
            verifyLine.setTextColor(last != null && GameCheck.lastFoundProblem(this) ? Look.ERROR : Look.MUTED);
        }
        final boolean busy = launched || importing || (startRequested && !checked);
        startButton.setEnabled(!busy);
        startButton.setAlpha(busy ? 0.7f : 1f);
        if (launched) {
            startKanji.setText("出陣");
            startLabel.setText(Tr.t("Starting…"));
        } else if (startRequested && !checked) {
            startKanji.setText("出陣");
            startLabel.setText(Tr.t("Checking for updates…"));
        } else if (ready) {
            startKanji.setText("出陣");
            startLabel.setText(Tr.t("Start Game").toUpperCase(Locale.getDefault()));
        } else {
            startKanji.setText("選択");
            startLabel.setText(Tr.t("Choose Game File").toUpperCase(Locale.getDefault()));
        }
        startLabel.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, startLabel.getText().length() > 18 ? 15 : 18);
    }

    private void status(String glyph, int color, String title, String line, String action) {
        statusIcon.setSpec(glyph);
        statusIcon.setColor(color);
        final GradientDrawable ring = new GradientDrawable();
        ring.setShape(GradientDrawable.OVAL);
        ring.setColor(android.graphics.Color.TRANSPARENT);
        ring.setStroke(Math.max(1, Look.dp(this, 1.5f)), color);
        statusRing.setBackground(ring);
        statusTitle.setText(title);
        statusLine.setText(line);
        statusAction.setVisibility(action != null ? View.VISIBLE : View.GONE);
        if (action != null) statusAction.setText(action);
    }

    // --- the settings, help and GPU pages' launcher rows ------------------------------------------

    /** Settings > System on the start screen: the game file, updates, What's New, credits. */
    private void launcherSystemRows(SettingsMenu rows) {
        final boolean present = AppFiles.hasGameData(this);
        final String problem = present ? AppFiles.gameProblem(this) : null;
        rows.valueRow(Tr.t("Game File"), !present ? Tr.t("No game file yet") : problem != null ? problem
                        : AppFiles.discDifferences(this) != null ? Tr.t("RBSJ08, changed") : "RBSJ08",
                Tr.t("Your own ISO or RVZ: unpacked once, or played straight from the file."),
                Tr.t("Change"), !importing, this::pickDisc);
        final String checked = present ? GameCheck.lastLine(this) : null;
        rows.valueRow(Tr.t("Verify Game File"), checked != null ? checked : present ? Tr.t("Not checked yet") : null,
                Tr.t("Checks that your game file is whole and undamaged, and the translation patch's files. "
                        + "A translated (patched) game file is fine."),
                Tr.t("Verify"), present && !importing, () -> GameCheck.start(this, null));
        final GamePatch.Info patch = GamePatch.installed(this, settings.activePatch());
        rows.valueRow(Tr.t("Translation Patch"), patch != null ? GamePatch.label(patch) : Tr.t("None (Japanese)"),
                Tr.t("Indonesian, laid over your game file: install, update, switch or remove it."),
                Tr.t("Open"), !importing, this::openPatches);
        rows.valueRow(Tr.t("Check for Updates"), Updater.displayVersion(this), Tr.t("Check"), this::checkByHand);
        rows.toggleRow(Tr.t("Auto Update"), BuildConfig.ONLINE_UPDATES ? Tr.t("Update on launch")
                        : Tr.t("Updates are sent by hand for now."),
                settings.autoUpdate(), BuildConfig.ONLINE_UPDATES, on -> settings.setAutoUpdate(on));
        rows.actionRow(Tr.t("What's New"), Tr.t("What each version brought."), Tr.t("Open"),
                () -> ReleaseNotes.showAll(this));
        rows.recordQualityRow();
        rows.recordingAudioRow();
        rows.actionRow(Tr.t("Help and Log"), Tr.t("Share a log, device info, testing options, reset and clear."),
                Tr.t("Open"), this::openHelp);
        rows.valueRow(Tr.t("Credits"), SettingsMenu.CREDITS_LINE, Tr.t("Open"),
                () -> SettingsMenu.showCredits(this));
        rows.actionRow(Tr.t("Project page on GitHub"), PROJECT_URL.replace("https://", ""), Tr.t("Open"),
                () -> openWeb(PROJECT_URL));
    }

    /** Help and Log: what a problem report needs, the testing options, reset and clear. */
    private void helpRows(SettingsMenu rows) {
        rows.logRows();
        rows.testingRow();
        rows.resetRow(gameProcess() != 0);
        rows.actionRow(Tr.t("Project page on GitHub"), Tr.t("Report a problem or read what others found."),
                Tr.t("Open"), () -> openWeb(PROJECT_URL + "/issues"));
    }

    /** Settings > Save Data from the start screen: the import runs here, a game in the background ended first. */
    void importSave(File file) {
        final Runnable redraw = () -> {
            if (settingsPage != null) settingsPage.redraw();
            refresh();
        };
        if (file != null) SaveData.importFile(this, file, this::endGame, redraw);
        else SaveData.undoLastImport(this, this::endGame, redraw);
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        if (waitingUpdate != null) {
            outState.putBundle(STATE_WAITING_UPDATE, waitingUpdate.toBundle());
        }
        outState.putBoolean(STATE_RECOMPLAUNCHER, byRecompLauncher);
        outState.putBoolean(STATE_WAITING_FILE_ACCESS, waitingFileAccess);
        outState.putBoolean(STATE_WAITING_PLAY_ACCESS, waitingPlayAccess);
        outState.putInt(STATE_FIRST_RUN_STEP, firstRunStep);
    }

    @Override
    protected void onResume() {
        super.onResume();
        showBetaEnded();
        DevTools.checkExpired(this);
        // The game couldn't read its files: which one and what to do, in place of "closed unexpectedly".
        final DamagedFile.Damage damage = DamagedFile.take(this);
        // The game died (maybe before its own log opened): say why and where the report is.
        final String crash = CrashReport.checkLastGameExit(this);
        // A notice on the start screen rather than a toast over its buttons.
        if (damage != null) showDamage(damage);
        else if (crash != null) noticeCrash(crash);
        // A Renderer or custom GPU driver that failed or crashed the last start is switched back.
        if (gameProcess() == 0) {
            final AppSettings fresh = new AppSettings(this);
            final String renderer = GpuDrivers.checkRendererLastStart(fresh, this);
            if (renderer != null) addNotice(Look.NOTICE_WARNING, Tr.t("Renderer back to Auto"), renderer, null, null);
            final GpuDrivers.Failure failure = GpuDrivers.checkDriverLastStart(this, fresh);
            if (failure != null) GpuDriverPage.showFailure(this, failure);
            final String lost = GpuDrivers.checkGpuLost(this, fresh);
            if (lost != null) {
                addNotice(Look.NOTICE_WARNING, Tr.t("The GPU stopped responding"), lost, Tr.t("Settings"),
                        () -> openSettings(SettingsMenu.DISPLAY));
            }
        }
        // Back from "Allow from this source": carry on with the update that was waiting for it.
        if (waitingUpdate != null && Updater.canInstall(this)) {
            final Updater.Release release = waitingUpdate;
            waitingUpdate = null;
            startUpdate(release);
        }
        // Back from "All files access".
        if (waitingFileAccess) {
            waitingFileAccess = false;
            if (AppFiles.hasFileAccess(this)) {
                browseDisc();
            }
        }
        if (waitingPlayAccess) {
            waitingPlayAccess = false;
            if (screen == FIRST_RUN && firstRunStep == 1 && AppFiles.hasFileAccess(this)) showFirstRun(2);
            next();
        }
        // A gamepad connected or gone while away: the start screen's hints follow.
        if (screen == HOME && !launched && Look.controllerConnected() != hintsShown) {
            setScreen(HOME, homePage());
            refresh();
        } else if (screen == FIRST_RUN && firstRun != null) {
            showFirstRun(firstRunStep);
        } else if (screen == GPU && gpuPage != null) {
            gpuPage.refresh();
        } else if (screen == PATCHES && patchPage != null) {
            patchPage.reload();
        }
    }

    // --- the game's process ------------------------------------------------------------------------

    /** The pid of the game's process (":game") while it runs, else 0. */
    int gameProcess() {
        final ActivityManager am = getSystemService(ActivityManager.class);
        final java.util.List<ActivityManager.RunningAppProcessInfo> all =
                am == null ? null : am.getRunningAppProcesses();
        if (all != null) {
            final String name = getPackageName() + ":game";
            for (ActivityManager.RunningAppProcessInfo info : all) {
                // One just ended still lists for a moment: it is no longer a game to Continue.
                if (!name.equals(info.processName) || info.pid == endedGame) continue;
                if (gameTaskAlive(am)) return info.pid;
                // Swiped from the recent apps: the task is gone, but some systems (MIUI) leave the
                // process behind with no game in it. Its runtime has already started once, so it must
                // not be reused; end it and start fresh.
                CrashReport.endedOnPurpose(this, info.pid);
                android.os.Process.killProcess(info.pid);
                endedGame = info.pid;
                return 0;
            }
        }
        return 0;
    }

    /** A task of this app still holds the game (paused behind this screen, or in a task of its own). */
    private boolean gameTaskAlive(ActivityManager am) {
        final String game = GameActivity.class.getName();
        for (ActivityManager.AppTask task : am.getAppTasks()) {
            try {
                final ActivityManager.RecentTaskInfo info = task.getTaskInfo();
                if (info == null) continue;
                if (info.numActivities > 1
                        || (info.baseActivity != null && game.equals(info.baseActivity.getClassName()))
                        || (info.topActivity != null && game.equals(info.topActivity.getClassName()))) {
                    return true;
                }
            } catch (IllegalArgumentException gone) {
                // The task ended while we looked.
            }
        }
        return false;
    }

    /** Ends a game still running in the background, so the next start is a fresh one. */
    void endGame() {
        final int pid = gameProcess();
        if (pid != 0) {
            GpuDrivers.endedOnPurpose(this);
            CrashReport.endedOnPurpose(this, pid);
            android.os.Process.killProcess(pid);
            endedGame = pid;
        }
    }

    // --- notices before playing --------------------------------------------------------------------

    /**
     * When the game file's archives aren't the original disc's sizes, says so once for those sizes,
     * with Play Anyway running `play`. True when the warning is showing (so the caller waits for it).
     */
    private boolean warnChangedDisc(Runnable play) {
        final String differences = AppFiles.discDifferences(this);
        if (differences == null) return false;
        final SharedPreferences prefs = getSharedPreferences("disc_check", MODE_PRIVATE);
        final String signature = AppFiles.discSignature(this);
        if (signature.equals(prefs.getString("warned", null))) return false;
        prefs.edit().putString("warned", signature).apply();
        new Sheet(this, Tr.t("This isn't the original disc"),
                Tr.t("The game file's archives differ from the original RBSJ08 disc, so the game may stop "
                        + "after the first screen or crash later. A dump of your own disc avoids this.")
                        + "\n\n" + differences)
                .action(Tr.t("Play Anyway"), null, true, false, play)
                // A translated ISO is changed on purpose: the check tells a whole one from a damaged one.
                .action(Tr.t("Verify Game File"), Tr.t("Checks that it is whole and undamaged"), false, false, () -> {
                    cancelStart();
                    GameCheck.start(this, null);
                })
                .action(Tr.t("Choose Another File"), null, false, false, () -> {
                    cancelStart();
                    pickDisc();
                })
                .onCancel(this::cancelStart)
                .show();
        refresh();
        return true;
    }

    /**
     * Adreno 5xx on Android 10 (DeviceProfile.oldAdreno5): not supported, said once, with Play Anyway
     * running `play` on OpenGL ES. True when the notice is showing.
     */
    private boolean warnOldGpu(Runnable play) {
        final String gpu = settings.gpuName();
        if (!DeviceProfile.oldAdreno5(gpu)) return false;
        final SharedPreferences prefs = getSharedPreferences("gpu_check", MODE_PRIVATE);
        if (gpu.equals(prefs.getString("warned", null))) return false;
        prefs.edit().putString("warned", gpu).apply();
        new Sheet(this, Tr.t("This GPU isn't supported"),
                gpu + Tr.t(" on Android 10 has a Vulkan driver that stops the game on its first screens. "
                        + "The game tries OpenGL ES instead, which may be slower or still close."))
                .action(Tr.t("Play Anyway"), null, true, false, play)
                .action(Tr.t("Cancel"), null, false, false, this::cancelStart)
                .onCancel(this::cancelStart)
                .show();
        return true;
    }

    /**
     * Asks for "All files access" and cannot be dismissed: the log, saves and textures live in
     * /sdcard/Basara2Heroes[-Beta]. The start carries on once it is given. (A new install asks on its
     * first first-run page instead: askFileAccessFirst.)
     */
    private void requireAccess() {
        if (accessSheet != null) accessSheet.dismiss();
        final Sheet sheet = new Sheet(this, Tr.t("Allow file access first"), Tr.t("The game writes its log to the ")
                + AppFiles.HOME
                + Tr.t(" folder on your phone's storage, so problems can be reported."))
                .step("1", Tr.t("Open Settings"), AppFiles.fileAccessStep())
                .step("2", Tr.t("Come back"), Tr.t("The game starts by itself."))
                .cancelable(false);
        accessSheet = sheet;
        sheet.action(Tr.t("Open Settings"), null, true, false, () -> {
            accessSheet = null;
            openFileAccessSettings();
        });
        sheet.show();
    }

    /** The system's "All files access" page (Android 10: its permission dialog); the start goes on when back. */
    void openFileAccessSettings() {
        waitingPlayAccess = true;
        if (android.os.Build.VERSION.SDK_INT < 30) {
            AppFiles.requestLegacyFileAccess(this);
            return;
        }
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (ActivityNotFoundException e) {
            waitingPlayAccess = false;
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            } catch (ActivityNotFoundException ignored) {
                Toast.makeText(this, Tr.t("Open Settings > Apps > special access > All files access"),
                        Toast.LENGTH_LONG).show();
            }
        }
    }

    /** Legacy storage permission (Android 10): carry on once answered. */
    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (waitingPlayAccess) {
            waitingPlayAccess = false;
            if (screen == FIRST_RUN && firstRunStep == 1 && AppFiles.hasFileAccess(this)) showFirstRun(2);
            next();
        } else if (waitingFileAccess && AppFiles.hasFileAccess(this)) {
            waitingFileAccess = false;
            browseDisc();
        }
    }

    /** A short message in the Sheet look, with one button; `then` runs when it goes (may be null). */
    void message(String title, String body, Runnable then) {
        final Sheet sheet = new Sheet(this, title, body).action(Tr.t("OK"), null, true, false, null);
        if (then != null) sheet.onDismiss(then);
        sheet.show();
    }

    /** A determinate progress bar in the launcher's gold. */
    ProgressBar progressBar() {
        final ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setProgressTintList(ColorStateList.valueOf(Look.GOLD));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(Look.BORDER));
        bar.setIndeterminateTintList(ColorStateList.valueOf(Look.GOLD));
        bar.setMax(1000);
        return bar;
    }

    /** A progress bar and a line under it, for a Sheet. */
    LinearLayout progressBox(ProgressBar bar, TextView label) {
        final LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.addView(bar, Ui.matchWidth(dp(4)));
        label.setGravity(Gravity.START);
        label.setTextColor(Look.TEXT2);
        box.addView(label, Ui.matchWidth(dp(6)));
        return box;
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) SystemBars.show(getWindow());
    }

    // --- updates -------------------------------------------------------------------------------

    /** Runs what follows the update check, once. */
    private void finishCheck() {
        final Runnable after = afterCheck;
        afterCheck = null;
        updating = false;
        refresh();
        if (after != null) after.run();
    }

    /** The latest GitHub release: installs it when newer. `automatic`: at app start, quiet unless there is news. */
    private void checkForUpdates(boolean automatic) {
        if (BuildConfig.BETA) {
            checkBeta(automatic);  // the lock is checked even while updates are sent by hand
            return;
        }
        // Opened by RecompLauncher: it installs every new release itself, so nothing is looked for here.
        if (byRecompLauncher) {
            if (!automatic) {
                message(Tr.t("Updated by RecompLauncher"),
                        Tr.t("RecompLauncher installs each new version of the app itself. Update it there; "
                                + "your settings and saves stay."), this::finishCheck);
            } else {
                finishCheck();
            }
            return;
        }
        if (!BuildConfig.ONLINE_UPDATES) {
            if (!automatic) {
                message(Tr.t("Updates are sent by hand for now"),
                        Tr.t("New versions come straight from the developer. Install the new APK over this one; "
                                + "your settings and saves stay."), this::finishCheck);
            } else {
                finishCheck();
            }
            return;
        }
        if (updating) {
            return;
        }
        updating = true;
        refresh();
        new Thread(() -> {
            Updater.Release found = null;
            String failure = null;
            try {
                found = Updater.latest();
            } catch (Exception e) {
                failure = e.getMessage();
            }
            final Updater.Release release = found;
            final String error = failure;
            main.post(() -> {
                if (isFinishing()) return;
                if (automatic && afterCheck == null && release != null && !release.required(Updater.installedVersion(this))) {
                    return;  // answered after the start went on without it
                }
                updating = false;
                refresh();
                final String installed = Updater.installedVersion(this);
                if (release != null && release.apkUrl != null && Updater.isNewer(release.version, installed)) {
                    if (release.required(installed)) {
                        afterCheck = null;
                        requireUpdate(release);
                    } else if (!automatic || settings.autoUpdate()) {
                        startUpdate(release);
                    } else if (!release.version.equals(settings.offeredUpdate())) {
                        settings.setOfferedUpdate(release.version);
                        new Sheet(this, Tr.t("Basara ") + release.version + Tr.t(" is available"),
                                Tr.t("Your saves and settings stay."))
                                .action(Tr.t("Update"), null, true, false, () -> startUpdate(release))
                                .action(Tr.t("Not Now"), null, false, false, this::finishCheck)
                                .onCancel(this::finishCheck)
                                .show();
                    } else {
                        finishCheck();
                    }
                } else if (!automatic) {
                    if (error != null) {
                        message(Tr.t("Couldn't check for updates"), error, this::finishCheck);
                    } else if (release == null || release.apkUrl == null) {
                        message(Tr.t("No Android download"), Tr.t("The latest release has no Android download."),
                                this::finishCheck);
                    } else {
                        new Sheet(this, Tr.t("You're up to date"), Tr.t("Basara ") + installed + Tr.t(" is the latest version."))
                                .action(Tr.t("OK"), null, true, false, null)
                                .onDismiss(this::finishCheck)
                                .show();
                    }
                } else {
                    finishCheck();
                }
            });
        }, "update-check").start();
    }

    /** An update this version must take: the game waits for it, and its sheet can't be put away. */
    private Updater.Release requiredUpdate;

    private void requireUpdate(Updater.Release release) {
        requiredUpdate = release;
        new Sheet(this, Tr.t("Update required"),
                Tr.t("This version can't be played any more. Install Basara ") + release.version
                        + Tr.t(" to keep playing; your saves and settings stay."))
                .action(Tr.t("Update"), null, true, false, () -> startUpdate(release))
                .cancelable(false)
                .show();
    }

    private void startUpdate(Updater.Release release) {
        final boolean required = release == requiredUpdate;
        if (!Updater.canInstall(this)) {
            final Sheet allow = new Sheet(this, Tr.t("Basara ") + release.version + Tr.t(" is available"),
                    Tr.t("To install updates, let Basara install apps."))
                    .step("1", Tr.t("Open Settings"), Tr.t("Turn on Allow from this source."))
                    .step("2", Tr.t("Come back"), Tr.t("The update carries on by itself."))
                    .action(Tr.t("Open Settings"), null, true, false, () -> {
                        waitingUpdate = release;
                        startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                                Uri.parse("package:" + getPackageName())));
                    });
            if (required) allow.cancelable(false);
            else allow.action(Tr.t("Not Now"), null, false, false, this::finishCheck).onCancel(this::finishCheck);
            allow.show();
            return;
        }
        final ProgressBar bar = progressBar();
        bar.setIndeterminate(true);
        final TextView label = text(Tr.t("Downloading…"), 14);
        final Sheet sheet = new Sheet(this, Tr.t("Updating to Basara ") + release.version,
                Tr.t("Your saves and settings stay."))
                .view(progressBox(bar, label))
                .cancelable(false);
        sheet.show();
        new Thread(() -> {
            String failure = null;
            try {
                Updater.downloadAndInstall(getApplicationContext(), release, (done, total) -> main.post(() -> {
                    bar.setIndeterminate(total <= 0);
                    if (total > 0) {
                        bar.setProgress((int) (done * 1000 / total));
                        label.setText(String.format(Locale.US, Tr.t("Downloading… %d of %d MB"),
                                done >> 20, total >> 20));
                    }
                }));
            } catch (Exception e) {
                failure = e.getMessage();
            }
            final String error = failure;
            main.post(() -> {
                if (error != null) {
                    sheet.dismiss();
                    message(Tr.t("The update failed"), error,
                            requiredUpdate != null ? () -> requireUpdate(requiredUpdate) : this::finishCheck);
                    return;
                }
                // The sheet stays up while Android installs: on success it ends this app; if the
                // install fails or the player cancels, UpdateReceiver closes it (installEnded).
                bar.setIndeterminate(false);
                bar.setProgress(1000);
                label.setText(Tr.t("Installing… Basara closes when the update is in."));
                showState(Tr.t("Installing Basara ") + release.version + "…");
                installing = sheet;
                afterInstall = requiredUpdate != null ? () -> requireUpdate(requiredUpdate) : this::finishCheck;
            });
        }, "update-download").start();
    }

    /** The update sheet while Android installs, so a failed or cancelled install can close it. */
    private static Sheet installing;
    /** What follows a failed or cancelled install: the required update's sheet again, or the game. */
    private static Runnable afterInstall;

    /** UpdateReceiver: the install failed or was cancelled. Main thread. */
    static void installEnded() {
        if (installing != null) {
            try {
                installing.dismiss();
            } catch (RuntimeException ignored) {
                // the screen went away meanwhile
            }
            installing = null;
        }
        final Runnable after = afterInstall;
        afterInstall = null;
        if (after != null) {
            try {
                after.run();
            } catch (RuntimeException ignored) {
                // the screen went away meanwhile
            }
        }
    }

    // --- Beta ----------------------------------------------------------------------------------

    /** Beta: may it still run (BetaGate)? `automatic`: at app start, quiet unless it has ended. */
    private void checkBeta(boolean automatic) {
        if (updating) {
            return;
        }
        updating = true;
        refresh();
        new Thread(() -> {
            String ended = null;
            String failure = null;
            Updater.Release found = null;
            try {
                ended = BetaGate.check();
                if (ended == null && BuildConfig.ONLINE_UPDATES) found = Updater.latestBeta();
            } catch (Exception e) {
                failure = e.getMessage();
            }
            final String reason = ended;
            final String error = failure;
            final Updater.Release beta = found;
            main.post(() -> {
                if (isFinishing()) return;
                updating = false;
                refresh();
                if (reason != null) {
                    afterCheck = null;
                    settings.setBetaEnded(reason);
                    showBetaEnded();
                } else if (automatic && afterCheck == null) {
                    // answered after the start went on without it
                } else if (beta != null && beta.beta > Updater.installedBeta(this)) {
                    // Every Beta updates itself, at start and from Check for Updates.
                    startUpdate(beta);
                } else if (!automatic) {
                    if (error != null) {
                        message(Tr.t("Couldn't check for updates"), error, this::finishCheck);
                    } else if (!BuildConfig.ONLINE_UPDATES) {
                        message(Tr.t("Updates are sent by hand for now"),
                                Tr.t("New versions come straight from the developer. Install the new APK over this one; "
                                        + "your settings and saves stay."), this::finishCheck);
                    } else {
                        new Sheet(this, Tr.t("You're up to date"), "Basara " + Updater.displayVersion(this)
                                + Tr.t(" is the latest Beta. Thanks for testing!"))
                                .action(Tr.t("OK"), null, true, false, null)
                                .onDismiss(this::finishCheck)
                                .show();
                    }
                } else {
                    finishCheck();
                }
            });
        }, "beta-check").start();
    }

    private boolean betaEndedShowing;

    /** Beta, once it has ended: the only way on is the release. Shown again each time the app returns. */
    private void showBetaEnded() {
        final String reason = settings.betaEnded();
        if (reason == null || betaEndedShowing) {
            return;
        }
        betaEndedShowing = true;
        endGame();
        new Sheet(this, Tr.t("The Beta has ended"), reason)
                .paragraph(Tr.t("Thanks for testing! Download Basara ") + BetaGate.RELEASE_VERSION
                        + Tr.t(" or later from the project's Releases page. It installs as its own app: load your "
                        + "disc there again, then uninstall this Beta."))
                .cancelable(false)
                .action(Tr.t("Download"), null, true, false, () -> openWeb(PROJECT_URL + "/releases/latest"))
                .action(Tr.t("Uninstall Beta"), null, false, true, () -> startActivity(new Intent(
                        Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + getPackageName()))))
                .action(Tr.t("Close"), null, false, false, this::finish)
                .onDismiss(() -> betaEndedShowing = false)
                .show();
    }

    void openWeb(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (ActivityNotFoundException e) {
            message(Tr.t("Open this page in a browser"), url, null);
        }
    }

    private String versionText() {
        try {
            final PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            if (BuildConfig.BETA && !BuildConfig.BETA_LABEL.isEmpty()) return info.versionName + " · " + BuildConfig.BETA_LABEL;
            return BuildConfig.BETA ? info.versionName + " · Beta " + info.getLongVersionCode() : info.versionName;
        } catch (PackageManager.NameNotFoundException e) {
            return "";
        }
    }

    // --- the game file -------------------------------------------------------------------------

    /**
     * The app's own file browser (FileBrowser), opening on Download. It needs "All files access";
     * without it the player can allow it, or use the system's picker instead.
     */
    void pickDisc() {
        refresh();
        if (AppFiles.hasFileAccess(this)) {
            browseDisc();
            return;
        }
        new Sheet(this, Tr.t("Allow file access"), Tr.t("To list the folders on this phone and find your ISO or RVZ."))
                .step("1", Tr.t("Open Settings"), AppFiles.fileAccessStep())
                .step("2", Tr.t("Come back"), Tr.t("The file browser opens by itself."))
                .action(Tr.t("Open Settings"), null, true, false, () -> {
                    waitingFileAccess = true;
                    if (android.os.Build.VERSION.SDK_INT < 30) {
                        AppFiles.requestLegacyFileAccess(this);
                        return;
                    }
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                Uri.parse("package:" + getPackageName())));
                    } catch (ActivityNotFoundException e) {
                        waitingFileAccess = false;
                        pickWithSystem();
                    }
                })
                .action(Tr.t("Use System Picker"), Tr.t("The phone's own file picker, without the permission"), false, false,
                        this::pickWithSystem)
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    private void browseDisc() {
        // Download, where a downloaded dump lands. On the first-run file page the way to load it is
        // already chosen there; elsewhere a sheet asks.
        FileBrowser.show(this, FileBrowser.downloads(), file -> chosen(Uri.fromFile(file)));
    }

    /** The first-run file page's "Search the phone's storage". */
    void browseForFirstRun() {
        if (!AppFiles.hasFileAccess(this)) {
            pickDisc();
            return;
        }
        browseDisc();
    }

    /**
     * Any file: the system has no type for .rvz, so the file itself is what gets checked. Opens on
     * the phone's Download folder rather than the picker's Recent view, where dumps usually are.
     */
    void pickWithSystem() {
        final Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(android.provider.DocumentsContract.EXTRA_INITIAL_URI, android.provider.DocumentsContract
                .buildDocumentUri("com.android.externalstorage.documents", "primary:Download"));
        intent.putExtra("android.content.extra.SHOW_ADVANCED", true);  // list the phone's own storage
        try {
            startActivityForResult(intent, REQUEST_DISC);
        } catch (ActivityNotFoundException e) {
            message(Tr.t("Use System Picker"), Tr.t("This phone has no file picker. Allow file access and use the "
                    + "app's own file browser instead."), null);
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_DISC && resultCode == RESULT_OK && data != null && data.getData() != null) {
            chosen(data.getData());
            return;
        }
        if (TextureImport.onResult(this, requestCode, resultCode, data)) return;
        // Settings > Save Data through the phone's own picker (without file access).
        SaveData.onResult(this, requestCode, resultCode, data, this::endGame);
    }

    /** A game file was picked: on the first-run page it loads the way chosen there, elsewhere a sheet asks. */
    private void chosen(Uri disc) {
        if (screen == FIRST_RUN && firstRun != null) loadGame(disc, firstRun.extract());
        else chooseHow(disc);
    }

    /**
     * Extract (the game unpacked once, about 4 GB: the fastest loading) or Read (straight from the ISO
     * or RVZ, which stays where it is: no space needed, for phones without 4 GB to spare).
     */
    private void chooseHow(Uri disc) {
        final boolean unpacked = AppFiles.isGameRoot(AppFiles.gameDir(this));
        new Sheet(this, Tr.t("How to load the game"), Tr.t("Both play the same game, and your saves stay."))
                .action(Tr.t("Extract"), Tr.t("Unpacks the game once, about 4 GB. The fastest loading."), true, false,
                        () -> loadGame(disc))
                .action(Tr.t("Read from File"), unpacked
                                ? Tr.t("Plays straight from the ISO or RVZ, which must stay where it is. Needs no space; "
                                        + "the unpacked copy (4 GB) is deleted.")
                                : Tr.t("Plays straight from the ISO or RVZ, which must stay where it is. Needs no space."),
                        false, false, () -> readInPlace(disc))
                .action(Tr.t("Cancel"), null, false, false, this::refresh)
                .onCancel(this::refresh)
                .show();
    }

    /** Extract (true) or Read from File, already chosen (the first-run file page). */
    void loadGame(Uri disc, boolean extract) {
        if (extract) loadGame(disc);
        else readInPlace(disc);
    }

    /** A Verify Game File ended (GameCheck): the start screen's card and Settings > System show its result. */
    void gameChecked() {
        refresh();
        if (settingsPage != null && screen == SETTINGS) settingsPage.redraw();
    }

    /** A game file is in: the first-run pages go on to the phone page, the start screen shows it ready. */
    private void gameLoaded() {
        warned = false;
        launched = false;
        if (screen == FIRST_RUN) {
            showFirstRun(3);
            return;
        }
        if (settingsPage != null && screen == SETTINGS) settingsPage.redraw();
        next();
    }

    /** Read mode: the file is checked and kept (its grant too), and the unpacked copy goes. */
    private void readInPlace(Uri disc) {
        endGame();  // a game still running from the old file must not carry on with the new one
        final ProgressBar bar = progressBar();
        bar.setIndeterminate(true);
        final Sheet dialog = new Sheet(this, Tr.t("Loading your game"), Tr.t("Looking at the game file…"))
                .view(progressBox(bar, text("", 14)))
                .cancelable(false);
        dialog.show();
        importing = true;
        refresh();
        new Thread(() -> {
            String result;
            try {
                result = useInPlace(disc);
            } catch (Exception e) {
                result = e.getMessage() != null ? e.getMessage() : e.toString();
            }
            final String failure = result;
            main.post(() -> {
                importing = false;
                dialog.dismiss();
                refresh();
                if (failure != null) {
                    loadFailed(disc, failure);
                } else {
                    gameLoaded();
                }
            });
        }, "game-read").start();
    }

    /** Null, or what went wrong. */
    private String useInPlace(Uri disc) throws IOException {
        final long[] sizes;
        try (ParcelFileDescriptor file = getContentResolver().openFileDescriptor(disc, "r")) {
            if (file == null) throw new IOException(Tr.t("Couldn't open that file."));
            final String problem = AppFiles.headerProblem(DiscImport.readHeader(file.getFd()));
            if (problem != null) return problem;
            sizes = DiscImport.fileSizes(file.getFd(), AppFiles.archivePaths());
        }
        if ("content".equals(disc.getScheme())) {
            try {
                // The system picker's grant, kept across restarts: the game opens the file every start.
                getContentResolver().takePersistableUriPermission(disc, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException e) {
                return Tr.t("This file's location can't be kept for later. Move it to the phone's storage "
                        + "(Download), or choose Extract.");
            }
        }
        final Uri old = AppFiles.gameSource(this);
        if (old != null && !old.equals(disc)) AppFiles.clearGameSource(this);
        AppFiles.setGameSource(this, disc, sizes);
        AppFiles.deleteRecursively(AppFiles.gameDir(this));
        return null;
    }

    private void loadGame(Uri disc) {
        endGame();  // a game still running from the old file must not carry on with the new one
        final ProgressBar bar = progressBar();
        bar.setIndeterminate(true);
        final TextView label = text(Tr.t("Looking at the game file…"), 14);
        final AtomicBoolean cancel = new AtomicBoolean();
        final Sheet dialog = new Sheet(this, Tr.t("Loading your game"),
                Tr.t("Unpacked once, about 4 GB. Keep the app open until it is done."))
                .view(progressBox(bar, label))
                .cancelable(false);
        dialog.actionStay(Tr.t("Cancel"), true, name -> {
            cancel.set(true);
            name.setText(Tr.t("Stopping…"));
            label.setText(Tr.t("Stopping…"));
        });
        dialog.show();
        importing = true;
        refresh();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        new Thread(() -> {
            String result;
            try {
                result = unpack(disc, (done, total) -> {
                    main.post(() -> {
                        if (cancel.get()) {
                            return;
                        }
                        bar.setIndeterminate(false);
                        bar.setProgress((int) (done * 1000 / Math.max(total, 1)));
                        label.setText(String.format(Locale.ROOT, Tr.t("%.1f of %.1f GB"),
                                done / (double) (1 << 30), total / (double) (1 << 30)));
                    });
                    return !cancel.get();
                });
            } catch (Exception e) {
                AppFiles.deleteRecursively(stagingDir());
                result = e.getMessage();
            }
            final String failure = result;
            main.post(() -> {
                importing = false;
                dialog.dismiss();
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                refresh();
                if (failure != null && !failure.equals(DiscImport.CANCELLED)) {
                    loadFailed(disc, failure);
                } else if (failure == null) {
                    // A new game file: its notices again, then the game.
                    gameLoaded();
                }
            });
        }, "game-import").start();
    }

    /** A game file that couldn't be loaded; one the reader found damaged or short can be checked (Verify Game File). */
    private void loadFailed(Uri disc, String failure) {
        final boolean read = DamagedFile.readProblem(failure);
        final Sheet sheet = new Sheet(this, Tr.t("Couldn't load the game"), DamagedFile.explain(failure)
                + Tr.t("\n\nNothing was changed."));
        if (read) {
            sheet.action(Tr.t("Check This File"), Tr.t("Verify Game File: what is wrong with it, and where"), true, false,
                    () -> GameCheck.start(this, disc));
            sheet.action(Tr.t("Choose Another File"), null, false, false, this::pickDisc);
        }
        sheet.action(Tr.t("OK"), null, !read, false, null);
        sheet.show();
    }

    private File stagingDir() { return new File(AppFiles.dataDir(this), "game.importing"); }

    /** Into the staging folder, checked, then swapped in; saves stay. Null, or what went wrong. */
    private String unpack(Uri disc, DiscImport.Listener listener) throws IOException {
        try (ParcelFileDescriptor file = getContentResolver().openFileDescriptor(disc, "r")) {
            if (file == null) throw new IOException(Tr.t("Couldn't open that file."));
            final String problem = AppFiles.headerProblem(DiscImport.readHeader(file.getFd()));
            if (problem != null) return problem;
            final File staging = stagingDir();
            AppFiles.deleteRecursively(staging);
            if (!staging.mkdirs()) throw new IOException(Tr.t("Couldn't create ") + staging);
            final String failure = DiscImport.extract(file.getFd(), staging.getPath(),
                    AppFiles.dataDir(this).getUsableSpace(), listener);
            final String result = failure != null ? failure : install(staging);
            AppFiles.deleteRecursively(staging);
            return result;
        }
    }

    /** The checked game at `root` becomes the game. Null, or why it can't. */
    private String install(File root) throws IOException {
        final String problem = AppFiles.gameProblem(root);
        if (problem != null) return problem;
        final File game = AppFiles.gameDir(this);
        AppFiles.deleteRecursively(game);
        if (!root.renameTo(game)) throw new IOException(Tr.t("Couldn't move the game into place."));
        AppFiles.clearGameSource(this);  // unpacked: Read mode's file is no longer needed
        return null;
    }

    // --- views ---------------------------------------------------------------------------------

    private TextView text(String value, int sp) {
        return Look.text(this, value, sp, Look.TEXT2);
    }

    // The app's colors (Ui), under the names the other screens use.
    static final int ACCENT = Ui.ACCENT;
    static final int SURFACE = Ui.SURFACE;
    static final int BACKGROUND = Ui.BG;
    static final int RAISED = Ui.ACTIVE;
    static final int MUTED = Ui.SECONDARY;
    static final int FAINT = Ui.MUTED;
    static final int GREEN = Ui.SUCCESS;
    static final int AMBER = Ui.WARNING;
    static final android.graphics.Typeface MEDIUM = Ui.MEDIUM;

    int dp(int value) {
        return Look.dp(this, value);
    }
}
