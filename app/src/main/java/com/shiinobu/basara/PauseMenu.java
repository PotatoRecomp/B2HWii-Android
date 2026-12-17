package com.shiinobu.basara;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.drawable.ColorDrawable;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * The in-game menu over the paused game, after Pause.dc.html and Settings.dc.html (the mockups the owner
 * approved on 2026-12-15), in the launcher's look (Look) and laid out for a landscape screen:
 * - the pause screen: Resume, Settings, the touch layout editor, Restart and Quit down the left, and
 *   Quick Settings beside them;
 * - the settings screen: the categories down the left, the open one's rows on the right, drawn by the
 *   same SettingsMenu as the launcher's Settings page.
 * Touch and a gamepad both reach everything: the D-pad moves a gold focus ring, A picks, B goes back
 * (settings, then the game), L1 / R1 switch the panel (pause) or the category (settings) and Start closes
 * the menu. What the game can change while playing applies at once; settings read at start carry a
 * RESTART tag, and Restart counts them while any waits.
 */
final class PauseMenu {
    /** The game behind the pause screen: the mockup's ink at 80%. The settings screen is near solid, to read. */
    private static final int DIM = 0xCC0B0908, DIM_SETTINGS = 0xF20B0908;
    /** The widest the pause screen grows: a tablet keeps a phone's proportions, centred. */
    private static final int MAX_WIDTH_DP = 940;

    private final GameActivity game;
    private final boolean inSession;
    /** A short screen (720 lines at 2x, or a large display size): tighter margins and buttons. */
    private final boolean compact;
    /** A gamepad is connected: its buttons are named in the corners. */
    private final boolean pad;
    private final Dialog dialog;
    private final FrameLayout root;
    private final View pauseView, settingsView;
    private final LinearLayout quickRows, rows;
    private final SettingsMenu quick, menu;
    /** The categories; Save State among them while save states are on and this is no LAN game. */
    private final int[] sections;
    private final boolean states;
    private LinearLayout tabs;
    private ScrollView tabScroll, rowsScroll;
    private TextView title, about, note, restartCount;
    private View resume, settingsButton, restartButton, restartNow, chosenTab;
    /** Start went down while the menu was open (see onKey). */
    private boolean startDown;

    /** `ring`: opened from a gamepad, so the gold focus ring starts on Resume. */
    PauseMenu(GameActivity game, boolean inSession, boolean ring) {
        this.game = game;
        this.inSession = inSession;
        states = game.saveStatesShown(inSession);
        sections = SettingsMenu.gameSections(states);
        final android.util.DisplayMetrics screen = game.getResources().getDisplayMetrics();
        final int widthDp = Math.round(screen.widthPixels / screen.density);
        compact = screen.heightPixels / screen.density < 380;
        pad = Look.controllerConnected();

        quickRows = new LinearLayout(game);
        quickRows.setOrientation(LinearLayout.VERTICAL);
        quick = new SettingsMenu(game, quickRows, true, game::applyLiveSettings);
        rows = new LinearLayout(game);
        rows.setOrientation(LinearLayout.VERTICAL);
        menu = new SettingsMenu(game, rows, true, game::applyLiveSettings);
        menu.systemRows = game::systemRows;
        menu.stateRows = game::stateRows;
        // Closes the menu so the game runs: a save state is made at its next frame; Settings > Textures'
        // Save On-Screen Textures and Reload Textures happen at its next frames.
        menu.resumeGame = this::close;

        root = new FrameLayout(game);
        // Clear of a camera cutout on either short edge, and of bars a swipe brings in; the dim itself
        // reaches every edge (the window covers the cutout, below).
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            final Insets room = SystemBars.bars(insets, true);
            v.setPadding(room.left, room.top, room.right, room.bottom);
            return SystemBars.consumed(insets);
        });
        pauseView = pauseScreen(widthDp);
        root.addView(pauseView, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        settingsView = settingsScreen(widthDp);
        root.addView(settingsView, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));

        menu.pendingChanged = this::showPending;
        quick.pendingChanged = this::showPending;

        dialog = new Dialog(game, android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen);
        dialog.setContentView(root);
        final Window w = dialog.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT);
            final WindowManager.LayoutParams attrs = w.getAttributes();
            attrs.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            w.setAttributes(attrs);
        }
        dialog.setOnShowListener(d -> SystemBars.hide(w));
        dialog.setOnCancelListener(d -> game.resumeFromMenu());
        dialog.setOnDismissListener(d -> game.hideSystemBars());
        dialog.setOnKeyListener((d, keyCode, event) -> onKey(keyCode, event));
        // A new language: the menu is made again around the same category (the game stays paused).
        menu.languageChanged = () -> root.post(() -> {
            final int open = menu.section();
            final boolean focused = !root.isInTouchMode();
            dialog.dismiss();
            final PauseMenu again = new PauseMenu(game, inSession, focused);
            again.openSettings(open, focused);
            again.show();
        });
        // Save States switched on or off (Settings > System): the categories and the pause screen again.
        menu.sectionsChanged = menu.languageChanged;
        showPause(resume, ring);
    }

    void show() {
        dialog.show();
    }

    private void close() {
        dialog.dismiss();
        game.resumeFromMenu();
    }

    /** Save states are off: a sheet offers to switch them on, and the menu opens again on their slots. */
    private void offerSaveStates() {
        new Sheet(game, Tr.t("Turn on Save States?"), Tr.t("A test feature: save the whole game into one of three "
                + "slots and load it back. Not in LAN games. Settings > System turns it off again."))
                .action(Tr.t("Turn On"), null, true, false, () -> root.post(() -> {
                    game.switchOnSaveStates();
                    final boolean focused = !root.isInTouchMode();
                    dialog.dismiss();
                    final PauseMenu again = new PauseMenu(game, inSession, focused);
                    again.openSettings(SettingsMenu.STATES, focused);
                    again.show();
                }))
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    // --- the pause screen ------------------------------------------------------------------------

    /**
     * The pause screen (docs-ui/DESIGN.md §4): the title; on the left a big Resume, the four one-tap
     * actions in a 2 x 2 grid (Save State, Record, Settings, Edit Layout) and a quieter row with Restart,
     * Leave LAN and Quit; Quick Settings beside them.
     */
    private View pauseScreen(int widthDp) {
        final GameActivity a = game;
        final int side = compact ? 20 : 32;
        final Column page = new Column(a, dp(MAX_WIDTH_DP));
        page.setPadding(dp(side), dp(compact ? 10 : 20), dp(side), dp(compact ? 10 : 20));

        final LinearLayout header = new LinearLayout(a);
        header.setGravity(Gravity.BOTTOM);
        final LinearLayout names = new LinearLayout(a);
        names.setOrientation(LinearLayout.VERTICAL);
        final TextView mark = Look.kanji(a, "一時停止", 12, Look.GOLD, false);
        mark.setLetterSpacing(0.3f);
        names.addView(mark);
        names.addView(Look.heading(a, Tr.t("Paused"), compact ? 22 : 26));
        header.addView(names, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (pad) {
            // The letters on the pad in hand (PadLayout): a Nintendo pad selects with B, at the bottom.
            final int labels = PadLayout.current(a);
            header.addView(hints(new String[] {PadLayout.confirm(labels), Tr.t("Select")},
                    new String[] {PadLayout.back(labels), Tr.t("Resume")},
                    new String[] {"L / R", Tr.t("Switch panel")}));
        }
        page.addView(header, Ui.matchWidth(0));

        final LinearLayout body = new LinearLayout(a);
        final LinearLayout.LayoutParams bodyParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        bodyParams.topMargin = dp(compact ? 8 : 14);
        page.addView(body, bodyParams);

        final LinearLayout actions = new LinearLayout(a);
        actions.setOrientation(LinearLayout.VERTICAL);
        final int gap = compact ? 6 : 8;
        resume = resumeButton();
        actions.addView(resume, Ui.matchWidth(0));

        final java.util.List<View> tiles = new java.util.ArrayList<>();
        if (states || game.saveStatesOffered(inSession)) {
            // Save states (experimental): straight to the Save State category's slots. While they are off the
            // tile offers to switch them on: the switch alone, low in Settings > System, went unfound (Poco).
            tiles.add(actionTile(Look.Glyph.SAVE, Look.GOLD, Tr.t("Save State"),
                    states ? Tr.t("3 slots") : Tr.t("Off: tap to turn on"), v -> {
                        if (states) openSettings(SettingsMenu.STATES, false);
                        else offerSaveStates();
                    }));
        }
        // The in-app recorder (GameRecorder): the menu closes and the recording starts, or the one running ends.
        final boolean recording = GameRecorder.recording();
        final AppSettings settings = new AppSettings(a);
        final int quality = Math.max(0, Math.min(GameRecorder.QUALITIES.length - 1, settings.recordQuality()));
        tiles.add(actionTile(recording ? Look.Glyph.STOP : Look.Glyph.RECORD, recording ? Look.ERROR : Look.GOLD,
                recording ? Tr.t("Stop Recording") : Tr.t("Record"),
                recording ? Tr.t("Recording now") : GameRecorder.QUALITIES[quality][0] + "p · "
                        + GameRecorder.QUALITIES[quality][1] + " FPS", v -> {
                    close();
                    game.toggleRecording();
                }));
        settingsButton = actionTile(Look.Glyph.SLIDERS, Look.GOLD, Tr.t("Settings"), Tr.t("Every setting"),
                v -> openSettings(menu.section(), false));
        tiles.add(settingsButton);
        tiles.add(actionTile(Look.Glyph.MOVE, Look.GOLD, Tr.t("Edit Controls Layout"), Tr.t("Move, resize, opacity"), v -> {
            dialog.dismiss();
            game.startLayoutEdit();  // the editor keeps the game paused, and resumes it when it closes
        }));
        for (int i = 0; i < tiles.size(); i += 2) {
            final View right = i + 1 < tiles.size() ? tiles.get(i + 1) : new View(a);
            actions.addView(Look.equalRow(a, gap, tiles.get(i), right), Ui.matchWidth(dp(gap)));
        }

        // The rarer ones, quieter: Restart (with the settings that wait for it), Leave LAN, Quit.
        final LinearLayout rare = new LinearLayout(a);
        final LinearLayout restart = smallAction(Look.Glyph.RESTART, Look.GOLD, Tr.t("Restart"), Look.TEXT2, Look.BORDER,
                v -> game.confirmRestart(null));
        restartCount = Look.badge(a, "", 0xFF1B1300, Look.GOLD, Look.GOLD);
        final LinearLayout.LayoutParams countParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        countParams.leftMargin = dp(6);
        restart.addView(restartCount, countParams);
        restartButton = restart;
        addRare(rare, restart);
        if (inSession) {
            addRare(rare, smallAction(Look.Glyph.EXIT, Look.GOLD, Tr.t("Leave LAN"), Look.TEXT2, Look.BORDER, v -> {
                close();
                game.leaveSession();
            }));
        }
        final LinearLayout quit = smallAction(Look.Glyph.POWER, Look.ERROR, Tr.t("Quit"), Look.ERROR, Look.ERROR_EDGE,
                v -> game.confirmQuit());
        quit.setContentDescription(Tr.t("Quit Game"));
        addRare(rare, quit);
        actions.addView(rare, Ui.matchWidth(dp(compact ? 10 : 14)));

        // A short screen, a large font or a LAN game's extra button: the column scrolls rather than cuts.
        final ScrollView actionScroll = new ScrollView(a);
        actionScroll.setVerticalScrollBarEnabled(false);
        actionScroll.addView(actions);
        final int contentDp = Math.min(widthDp, MAX_WIDTH_DP) - 2 * side;
        final int actionsDp = Math.max(280, Math.min(400, Math.round(contentDp * 0.46f)));
        body.addView(actionScroll, new LinearLayout.LayoutParams(dp(actionsDp), ViewGroup.LayoutParams.MATCH_PARENT));

        final LinearLayout panel = new LinearLayout(a);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackground(Look.box(a, 0xEB16110F, Look.BORDER));
        final int inner = compact ? 12 : 18;
        panel.setPadding(dp(inner), dp(compact ? 8 : 12), dp(inner), dp(compact ? 4 : 8));
        final LinearLayout panelHead = new LinearLayout(a);
        panelHead.setGravity(Gravity.CENTER_VERTICAL);
        panelHead.addView(Look.bold(a, Tr.t("Quick Settings"), 15, Look.WASHI),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        panelHead.addView(Look.text(a, Tr.t("Applies at once"), 12, Look.MUTED));
        panel.addView(panelHead, Ui.matchWidth(0));
        final ScrollView quickScroll = scroller();
        quickScroll.addView(quickRows);
        panel.addView(quickScroll, flushParams(dp(4)));
        final LinearLayout.LayoutParams panelParams = new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.MATCH_PARENT, 1f);
        panelParams.leftMargin = dp(compact ? 16 : 24);
        body.addView(panel, panelParams);
        return page;
    }

    /** Resume: the big crimson button with the gold edge, its triangle filled, 再開 on the right. */
    private LinearLayout resumeButton() {
        final LinearLayout button = new LinearLayout(game);
        button.setGravity(Gravity.CENTER_VERTICAL);
        button.setPadding(dp(18), dp(4), dp(16), dp(4));
        button.setMinimumHeight(dp(compact ? 52 : 60));
        button.setBackground(Look.touch(game, Look.CRIMSON, Look.GOLD));
        button.addView(new Look.Glyph(game, Look.Glyph.PLAY, Look.GOLD_LIGHT, 1.75f).filled(),
                new LinearLayout.LayoutParams(dp(20), dp(20)));
        final TextView name = Look.bold(game, Tr.t("Resume"), compact ? 17 : 18, Look.WASHI);
        name.setLetterSpacing(0.04f);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams nameParams = new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        nameParams.leftMargin = dp(14);
        button.addView(name, nameParams);
        button.addView(Look.kanji(game, "再開", 16, Look.GOLD_LIGHT, true));
        button.setContentDescription(Tr.t("Resume"));
        return Look.focusable(button, v -> close());
    }

    /** One of the grid's actions (Look.tile), a little shorter on a short screen. */
    private LinearLayout actionTile(String glyph, int glyphColor, String label, String about, View.OnClickListener click) {
        final LinearLayout tile = Look.tile(game, glyph, glyphColor, label, about, click);
        tile.setMinimumHeight(dp(compact ? 52 : 60));
        return tile;
    }

    /** A quiet outline button of the bottom row: a line icon and a short label, 48 dp tall. */
    private LinearLayout smallAction(String glyph, int glyphColor, String label, int textColor, int edge,
                                     View.OnClickListener click) {
        final LinearLayout button = new LinearLayout(game);
        button.setGravity(Gravity.CENTER);
        button.setPadding(dp(10), 0, dp(10), 0);
        button.setMinimumHeight(dp(Look.TOUCH));
        button.setBackground(Look.touch(game, android.graphics.Color.TRANSPARENT, edge));
        button.addView(new Look.Glyph(game, glyph, glyphColor, 1.75f), new LinearLayout.LayoutParams(dp(16), dp(16)));
        final TextView name = Look.bold(game, label, 13, textColor);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams nameParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        nameParams.leftMargin = dp(8);
        button.addView(name, nameParams);
        button.setContentDescription(label);
        return Look.focusable(button, click);
    }

    private void addRare(LinearLayout row, View button) {
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        if (row.getChildCount() > 0) params.leftMargin = dp(compact ? 6 : 8);
        row.addView(button, params);
    }

    /** The pause screen, with `focus` taking the gamepad's ring (`ring`: also out of touch mode). */
    private void showPause(View focus, boolean ring) {
        settingsView.setVisibility(View.GONE);
        pauseView.setVisibility(View.VISIBLE);
        root.setBackgroundColor(DIM);
        quick.show(SettingsMenu.QUICK);  // drawn again: the settings screen may have changed its values
        focus(focus, ring);
    }

    /** L1 / R1 on the pause screen: from the actions to Quick Settings and back. */
    private void switchPanel() {
        final View focused = root.findFocus();
        // From touch: the window leaves touch mode, so the ring shows on the first quick row.
        if ((focused == null || !inside(focused, quickRows)) && quickRows.requestFocusFromTouch()) return;
        resume.requestFocusFromTouch();
    }

    // --- the settings screen ---------------------------------------------------------------------

    /** Settings.dc.html: the categories down the left; the open one's heading, rows and footer. */
    private View settingsScreen(int widthDp) {
        final GameActivity a = game;
        final LinearLayout page = new LinearLayout(a) {
            @Override
            public View focusSearch(View focused, int direction) {
                final View next = super.focusSearch(focused, direction);
                // Left out of the rows lands on the open category, not on whichever is level with the row.
                if (direction == View.FOCUS_LEFT && next != null && chosenTab != null && inside(next, tabs)
                        && !inside(focused, tabs)) {
                    return chosenTab;
                }
                return next;
            }
        };

        final LinearLayout nav = new LinearLayout(a);
        nav.setOrientation(LinearLayout.VERTICAL);
        nav.setBackgroundColor(Look.PANEL_LOW);
        nav.setPadding(dp(10), dp(compact ? 8 : 14), dp(10), dp(compact ? 8 : 12));
        final LinearLayout navHead = new LinearLayout(a);
        navHead.setGravity(Gravity.CENTER_VERTICAL);
        // Back to the pause screen by touch (B and the phone's Back do the same).
        final FrameLayout back = new FrameLayout(a);
        back.setBackground(Look.touch(a, Color.TRANSPARENT, Look.BORDER));
        back.addView(new Look.Glyph(a, Look.Glyph.BACK, Look.WASHI, 2f),
                new FrameLayout.LayoutParams(dp(18), dp(18), Gravity.CENTER));
        back.setContentDescription(Tr.t("Back"));
        Look.focusable(back, v -> showPause(settingsButton, false));
        navHead.addView(back, new LinearLayout.LayoutParams(dp(Look.TOUCH), dp(Look.TOUCH)));
        final TextView heading = Look.heading(a, Tr.t("Settings"), 18);
        heading.setSingleLine(true);
        heading.setEllipsize(android.text.TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams headingParams = new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        headingParams.leftMargin = dp(8);
        navHead.addView(heading, headingParams);
        navHead.addView(Look.kanji(a, "設定", 12, Look.GOLD, false));
        nav.addView(navHead, Ui.matchWidth(0));
        tabs = new LinearLayout(a);
        tabs.setOrientation(LinearLayout.VERTICAL);
        tabScroll = scroller();
        tabScroll.addView(tabs);
        final LinearLayout.LayoutParams tabsParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        tabsParams.topMargin = dp(compact ? 6 : 10);
        nav.addView(tabScroll, tabsParams);
        final int navDp = Math.max(184, Math.min(240, Math.round(widthDp * 0.25f)));
        page.addView(nav, new LinearLayout.LayoutParams(dp(navDp), ViewGroup.LayoutParams.MATCH_PARENT));
        final View edge = new View(a);
        edge.setBackgroundColor(Look.BORDER);
        page.addView(edge, new LinearLayout.LayoutParams(Math.max(1, dp(1)), ViewGroup.LayoutParams.MATCH_PARENT));

        final LinearLayout content = new LinearLayout(a);
        content.setOrientation(LinearLayout.VERTICAL);
        final int side = compact ? 16 : 24;
        content.setPadding(dp(side), dp(compact ? 10 : 16), dp(side), dp(compact ? 4 : 8));
        final LinearLayout header = new LinearLayout(a);
        header.setGravity(Gravity.CENTER_VERTICAL);
        title = Look.heading(a, "", 20);
        title.setSingleLine(true);
        header.addView(title);
        about = Look.text(a, "", 12, Look.MUTED);
        about.setSingleLine(true);
        about.setEllipsize(android.text.TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams aboutParams = new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        aboutParams.leftMargin = dp(12);
        header.addView(about, aboutParams);
        if (pad) {
            final LinearLayout.LayoutParams hintParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            hintParams.leftMargin = dp(12);
            header.addView(hints(new String[] {"L / R", Tr.t("Category")},
                    new String[] {PadLayout.back(PadLayout.current(game)), Tr.t("Close")}),
                    hintParams);
        }
        content.addView(header, Ui.matchWidth(0));
        final View rule = Look.rule(a, Look.BORDER);
        ((LinearLayout.LayoutParams) rule.getLayoutParams()).topMargin = dp(compact ? 6 : 10);
        content.addView(rule);
        rowsScroll = scroller();
        rowsScroll.addView(rows);
        content.addView(rowsScroll, flushParams(0));

        // Saved as they change; what waits for Restart, and Restart itself while anything does.
        final LinearLayout footer = new LinearLayout(a);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        note = Look.text(a, "", 12, Look.MUTED);
        note.setMaxLines(2);
        note.setEllipsize(android.text.TextUtils.TruncateAt.END);
        footer.addView(note, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final LinearLayout now = new LinearLayout(a);
        now.setGravity(Gravity.CENTER);
        now.setPadding(dp(14), 0, dp(14), 0);
        now.setMinimumHeight(dp(Look.TOUCH));
        now.setBackground(Look.touchInset(a, Color.TRANSPARENT, Look.GOLD, 6));
        now.addView(new Look.Glyph(a, Look.Glyph.RESTART, Look.GOLD_LIGHT, 2f), new LinearLayout.LayoutParams(dp(14), dp(14)));
        final TextView nowLabel = Look.bold(a, Tr.t("Restart Now"), 13, Look.GOLD_LIGHT);
        nowLabel.setSingleLine(true);
        final LinearLayout.LayoutParams nowParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        nowParams.leftMargin = dp(8);
        now.addView(nowLabel, nowParams);
        now.setContentDescription(Tr.t("Restart Now"));
        Look.focusable(now, v -> game.confirmRestart(null));
        restartNow = now;
        final LinearLayout.LayoutParams restartParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        restartParams.leftMargin = dp(12);
        footer.addView(now, restartParams);
        content.addView(footer, Ui.matchWidth(dp(2)));
        page.addView(content, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        return page;
    }

    /** The settings screen on `section`, its tab taking the gamepad's ring (`ring`: also out of touch mode). */
    private void openSettings(int section, boolean ring) {
        pauseView.setVisibility(View.GONE);
        settingsView.setVisibility(View.VISIBLE);
        root.setBackgroundColor(DIM_SETTINGS);
        select(section);
        focus(chosenTab, ring);
    }

    /**
     * One category in the list (Look.navRow, as the launcher's settings list): its kanji in a square and
     * its name, the open one lit; 48 dp each, the list scrolls on a short screen.
     */
    private View tab(int section, boolean open) {
        final String label = SettingsMenu.name(section);
        final LinearLayout tab = Look.navRow(game, SettingsPage.kanji(section), null, label, null, open, false, true,
                v -> select(section));
        if (SettingsMenu.risky(section) && !open) ((TextView) tab.getChildAt(0)).setTextColor(Look.ERROR);
        if (SettingsMenu.disabled(section)) {
            tab.setAlpha(0.4f);  // Cheats in a build without them: listed, greyed, never opened
            tab.setFocusable(false);
            tab.setClickable(false);
            tab.setOnClickListener(null);
        }
        return tab;
    }

    /** Opens `section`: its tab lit, its heading, its rows. */
    private void select(int section) {
        if (SettingsMenu.disabled(section)) return;
        final boolean onTabs = tabs.hasFocus();  // a gamepad on the list stays on the one it opened
        final boolean onRows = rows.hasFocus();  // ...and one in the rows goes to the new rows' first
        menu.show(section);
        rowsScroll.scrollTo(0, 0);
        title.setText(SettingsMenu.name(section));
        about.setText(SettingsPage.about(section));
        tabs.removeAllViews();
        for (int id : sections) {
            final View tab = tab(id, id == section);
            tabs.addView(tab, Ui.matchWidth(tabs.getChildCount() == 0 ? 0 : dp(2)));
            if (id == section) chosenTab = tab;
        }
        if (onTabs || (onRows && !rows.requestFocus(View.FOCUS_DOWN))) chosenTab.requestFocus();
        final View lit = chosenTab;
        // Posted: the new tabs have no place until the next layout. On a list that scrolls (a short screen,
        // a large font) the open one comes to the middle.
        tabScroll.post(() -> {
            if (lit.getParent() == null) return;  // a quicker L / R drew the list again; its post scrolls
            tabScroll.smoothScrollTo(0, lit.getTop() + lit.getHeight() / 2 - tabScroll.getHeight() / 2);
        });
    }

    /** The next (1) or previous (-1) category that opens: L1 and R1. */
    private void step(int by) {
        int at = 0;
        for (int i = 0; i < sections.length; ++i) if (sections[i] == menu.section()) at = i;
        for (int to = at + by; to >= 0 && to < sections.length; to += by) {
            if (SettingsMenu.disabled(sections[to])) continue;
            select(sections[to]);
            return;
        }
    }

    /** The settings waiting for Restart: counted on Restart (pause screen) and in the footer (settings). */
    private void showPending() {
        final int waiting = SettingsMenu.pendingRestarts().size();
        final String count = waiting == 1 ? Tr.t("1 change waiting for Restart")
                : waiting + Tr.t(" changes waiting for Restart");
        restartCount.setText(String.valueOf(waiting));
        restartCount.setVisibility(waiting > 0 ? View.VISIBLE : View.GONE);
        restartButton.setContentDescription(Tr.t("Restart Game") + (waiting > 0 ? ", " + count : ""));
        final android.text.SpannableStringBuilder text = new android.text.SpannableStringBuilder(
                Tr.t("Saved automatically") + " · ");
        final int start = text.length();
        text.append(waiting > 0 ? count : Tr.t("Restart").toUpperCase(java.util.Locale.ROOT));
        text.setSpan(new android.text.style.ForegroundColorSpan(Look.GOLD_LIGHT), start, text.length(), 0);
        if (waiting == 0) text.append(" = ").append(Tr.t("from the next game start"));
        note.setText(text);
        restartNow.setVisibility(waiting > 0 ? View.VISIBLE : View.GONE);
    }

    // --- keys ------------------------------------------------------------------------------------

    /**
     * The keys, before the focused view sees them: B and Back go back, L1 / R1 switch the panel or the
     * category, Start closes the menu. The D-pad and A are the views' own (an A no view takes reaches the
     * focused one as the D-pad's centre, Android's fallback, as on the launcher).
     */
    private boolean onKey(int keyCode, KeyEvent event) {
        final boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        final boolean up = event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled();
        switch (keyCode) {
            case KeyEvent.KEYCODE_BACK:
            case KeyEvent.KEYCODE_BUTTON_B:
                if (!up) return true;
                final boolean ring = keyCode == KeyEvent.KEYCODE_BUTTON_B || fromPad(event);
                if (settingsView.getVisibility() == View.VISIBLE) showPause(settingsButton, ring);
                else close();
                return true;
            case KeyEvent.KEYCODE_BUTTON_L1:
            case KeyEvent.KEYCODE_BUTTON_R1:
                if (!down) return true;
                if (settingsView.getVisibility() == View.VISIBLE) {
                    step(keyCode == KeyEvent.KEYCODE_BUTTON_R1 ? 1 : -1);
                    // Nothing focused yet (opened by touch): the ring starts on the category now open.
                    if (root.findFocus() == null) chosenTab.requestFocusFromTouch();
                } else if (event.getRepeatCount() == 0) {
                    switchPanel();
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_START:
                // Only a press that began here closes: Start held in the game opened the menu, and that
                // same press may still repeat or let go after the menu is up.
                if (down && event.getRepeatCount() == 0) startDown = true;
                if (up && startDown) close();
                return true;
            default:
                return false;
        }
    }

    /** A gamepad's key (a pad's Select often arrives as Back). */
    static boolean fromPad(KeyEvent event) {
        final InputDevice device = event.getDevice();
        final int sources = event.getSource() | (device != null ? device.getSources() : 0);
        return (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (device != null && org.libsdl.app.SDLControllerManager.isKeyboardOnlyPad(device));
    }

    // --- pieces ----------------------------------------------------------------------------------

    /**
     * Gives `view` the focus once it is on screen. `ring`: a gamepad asked, so the window leaves touch
     * mode and the ring shows; else the focus only moves if a gamepad already has it (no ring by touch).
     */
    private void focus(View view, boolean ring) {
        if (view == null) return;
        root.post(() -> {
            if (ring) view.requestFocusFromTouch();
            else view.requestFocus();
        });
    }

    /** The gamepad's buttons and what they do here, while one is connected. */
    private LinearLayout hints(String[]... pairs) {
        final LinearLayout row = new LinearLayout(game);
        row.setGravity(Gravity.CENTER_VERTICAL);
        for (String[] pair : pairs) {
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (row.getChildCount() > 0) params.leftMargin = dp(16);
            row.addView(Look.padHint(game, pair[0], pair[1]), params);
        }
        return row;
    }

    /** A list that scrolls, its edges fading where there is more (no bar over the controls). */
    private ScrollView scroller() {
        final ScrollView scroll = new ScrollView(game);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setVerticalFadingEdgeEnabled(true);
        scroll.setFadingEdgeLength(dp(24));
        return scroll;
    }

    /**
     * The rows' list fills what is left and reaches 8 dp past both sides, so a focused or pressed row has
     * room round its text while the text lines up with the heading (as on the launcher's page).
     */
    private LinearLayout.LayoutParams flushParams(int top) {
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        params.topMargin = top;
        params.leftMargin = -dp(8);
        params.rightMargin = -dp(8);
        return params;
    }

    private static boolean inside(View view, ViewGroup group) {
        for (View at = view; at != null; at = at.getParent() instanceof View ? (View) at.getParent() : null) {
            if (at == group) return true;
        }
        return false;
    }

    private int dp(int value) {
        return Look.dp(game, value);
    }

    /** A column no wider than `max`, centred by its parent. */
    private static final class Column extends LinearLayout {
        private final int max;

        Column(Context context, int max) {
            super(context);
            this.max = max;
            setOrientation(VERTICAL);
        }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            if (MeasureSpec.getSize(widthSpec) > max) widthSpec = MeasureSpec.makeMeasureSpec(max, MeasureSpec.EXACTLY);
            super.onMeasure(widthSpec, heightSpec);
        }
    }
}
