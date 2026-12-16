package com.shiinobu.basara;

import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * Settings from the start screen (SettingsPortrait in the mockups): a back bar, the categories as a
 * sideways row of tabs (L1 / R1 on a gamepad), the category's brush kanji, name and line, then its rows,
 * drawn by the same SettingsMenu the game's menu uses, in the launcher's look and with each setting's
 * description. Help and Log is the same page with one category and no tabs.
 */
final class SettingsPage {
    private final LauncherActivity a;
    private final SettingsMenu menu;
    private final int[] sections;
    private final boolean help;
    private final Runnable back;
    private LinearLayout tabs;
    private HorizontalScrollView tabScroll;
    private ScrollView rowsScroll;
    private TextView mark, title, about;
    private final LinearLayout rows;
    private View view;

    /** The tabs' kanji, after the in-game menu mockup (表示 Display ... 系統 System); the game's menu shows them too. */
    static String kanji(int section) {
        switch (section) {
            case SettingsMenu.DISPLAY: return "表示";
            case SettingsMenu.GRAPHICS: return "画質";
            case SettingsMenu.PERFORMANCE: return "性能";
            case SettingsMenu.CONTROLS: return "操作";
            case SettingsMenu.SAVE_DATA: return "記録";
            case SettingsMenu.CHEATS: return "秘技";
            case SettingsMenu.TEXTURES: return "絵";
            case SettingsMenu.STATES: return "時";  // a moment kept (the fonts' subset has no 中断, a suspend save)
            default: return "系統";
        }
    }

    /** The line under each category's name, here and in the game's menu. */
    static String about(int section) {
        switch (section) {
            case SettingsMenu.DISPLAY: return Tr.t("Picture shape, resolution and the overlay");
            case SettingsMenu.GRAPHICS: return Tr.t("Sharpness, renderer and GPU driver");
            case SettingsMenu.PERFORMANCE: return Tr.t("Smoothness and phone heat");
            case SettingsMenu.CONTROLS: return Tr.t("Gamepad, touch controls and camera");
            case SettingsMenu.SAVE_DATA: return Tr.t("Back up your save and bring it back");
            case SettingsMenu.CHEATS: return Tr.t("They change your save: back it up first");
            case SettingsMenu.TEXTURES: return Tr.t("Mods, texture mods and HD textures");
            case SettingsMenu.STATES: return Tr.t("The whole game at a moment, kept and loaded back (experimental)");
            default: return Tr.t("Game file, updates and credits");
        }
    }

    SettingsPage(LauncherActivity activity, int section, boolean help, SettingsMenu.SystemRows systemRows, Runnable back) {
        a = activity;
        this.help = help;
        this.back = back;
        // Every category the game's menu has; Cheats only in a build with them (the game greys it out).
        sections = BuildConfig.CHEATS
                ? new int[] {SettingsMenu.DISPLAY, SettingsMenu.GRAPHICS, SettingsMenu.PERFORMANCE, SettingsMenu.CONTROLS,
                    SettingsMenu.SAVE_DATA, SettingsMenu.CHEATS, SettingsMenu.TEXTURES, SettingsMenu.SYSTEM}
                : new int[] {SettingsMenu.DISPLAY, SettingsMenu.GRAPHICS, SettingsMenu.PERFORMANCE, SettingsMenu.CONTROLS,
                    SettingsMenu.SAVE_DATA, SettingsMenu.TEXTURES, SettingsMenu.SYSTEM};
        rows = new LinearLayout(a);
        rows.setOrientation(LinearLayout.VERTICAL);
        menu = new SettingsMenu(a, rows, false, null);
        menu.systemRows = systemRows;
        menu.openGpuDrivers = a::openGpuDrivers;
        menu.manageMods = a::openMods;
        menu.saveImport = a::importSave;
        menu.languageChanged = () -> rows.post(() -> {
            // The tabs, title and footer in the new language, on the same category.
            build();
            select(menu.section());
            a.replaceSettingsView(this);
        });
        build();
        select(section);
    }

    View view() {
        return view;
    }

    /** Draws the open category again (a value changed elsewhere: a driver, an import). */
    void redraw() {
        menu.show(menu.section());
    }

    /** The next (1) or previous (-1) category: L1 and R1 on a gamepad. */
    void step(int by) {
        if (help) return;
        int at = 0;
        for (int i = 0; i < sections.length; ++i) if (sections[i] == menu.section()) at = i;
        final int to = Math.max(0, Math.min(sections.length - 1, at + by));
        if (sections[to] != menu.section()) select(sections[to]);
    }

    private void build() {
        // The page has no side padding of its own, so the tab row can run from screen edge to screen edge;
        // the header and `body` take the 20 dp sides. (The row used to reach the edge with a negative
        // margin, but a layout clips its children to its padding: the row's last 20 dp never drew, so even
        // scrolled to the end the last tab stayed cut, "Syste".)
        final int side = dp(20);
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(0, dp(16), 0, dp(12));

        final LinearLayout.LayoutParams headerParams = Ui.matchWidth(0);
        headerParams.leftMargin = side;
        headerParams.rightMargin = side;
        page.addView(Look.header(a, help ? Tr.t("Help and Log") : Tr.t("Settings"), help ? "助" : "設定",
                v -> back.run()), headerParams);

        if (!help) {
            tabs = new LinearLayout(a);
            tabs.setGravity(Gravity.CENTER_VERTICAL);
            // A tab cut at the screen's edge shows there are more; the row's own padding starts the first
            // tab and ends the last one in line with the page's text.
            tabs.setPadding(side, 0, side, 0);
            tabScroll = new HorizontalScrollView(a);
            tabScroll.setHorizontalScrollBarEnabled(false);
            // The side with more tabs fades out, which reads as "more" even when no tab happens to be cut.
            tabScroll.setHorizontalFadingEdgeEnabled(true);
            tabScroll.setFadingEdgeLength(dp(32));
            tabScroll.addView(tabs);
            page.addView(tabScroll, Ui.matchWidth(dp(12)));
        }

        final LinearLayout body = new LinearLayout(a);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(side, 0, side, 0);
        page.addView(body, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        final LinearLayout heading = new LinearLayout(a);
        heading.setGravity(Gravity.CENTER_VERTICAL);
        mark = Look.kanji(a, "", 28, Look.CRIMSON, true);
        heading.addView(mark);
        final LinearLayout names = new LinearLayout(a);
        names.setOrientation(LinearLayout.VERTICAL);
        title = Look.heading(a, "", 22);
        names.addView(title);
        about = Look.text(a, "", 12, Look.MUTED);
        names.addView(about);
        final LinearLayout.LayoutParams namesParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        namesParams.leftMargin = dp(10);
        heading.addView(names, namesParams);
        body.addView(heading, Ui.matchWidth(dp(16)));
        final View rule = Look.rule(a, Look.BORDER);
        ((LinearLayout.LayoutParams) rule.getLayoutParams()).topMargin = dp(10);
        body.addView(rule);

        rowsScroll = new ScrollView(a);
        rowsScroll.setVerticalScrollBarEnabled(false);
        // The rows reach 8 dp past the page's edge so a focused or pressed row has room round its text.
        final LinearLayout.LayoutParams rowsParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        if (rows.getParent() != null) ((ViewGroup) rows.getParent()).removeView(rows);  // a rebuild (new language)
        rowsScroll.addView(rows, rowsParams);
        final LinearLayout.LayoutParams scrollParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        scrollParams.leftMargin = -dp(8);
        scrollParams.rightMargin = -dp(8);
        body.addView(rowsScroll, scrollParams);

        final LinearLayout footer = new LinearLayout(a);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        final TextView saved = Look.text(a, Tr.t("Saved automatically") + " · ", 12, Look.MUTED);
        footer.addView(saved);
        final android.text.SpannableStringBuilder restart = new android.text.SpannableStringBuilder();
        restart.append(Tr.t("Restart").toUpperCase(java.util.Locale.ROOT));
        restart.setSpan(new android.text.style.ForegroundColorSpan(Look.GOLD_LIGHT), 0, restart.length(), 0);
        restart.append(" = ").append(Tr.t("from the next game start"));
        final TextView restartNote = Look.text(a, restart, 12, Look.MUTED);
        footer.addView(restartNote, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (!help && Look.controllerConnected()) footer.addView(Look.padHint(a, "L / R", Tr.t("Category")));
        body.addView(footer, Ui.matchWidth(dp(10)));
        view = page;
    }

    /** Opens `section`: its tab lit, its heading, its rows. */
    void select(int section) {
        menu.show(section);
        rowsScroll.scrollTo(0, 0);
        mark.setText(help ? "助" : kanji(section));
        title.setText(help ? Tr.t("Help and Log") : SettingsMenu.name(section));
        about.setText(help ? Tr.t("Send a log when something goes wrong") : about(section));
        if (tabs == null) return;
        final boolean onTabs = tabs.hasFocus();  // a gamepad on the tabs stays on the one it opened
        tabs.removeAllViews();
        View chosen = null;
        for (int id : sections) {
            final boolean on = id == section;
            final TextView tab = Look.segment(a, SettingsMenu.name(id), on, true, v -> select(id));
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (tabs.getChildCount() > 0) params.leftMargin = dp(8);
            tabs.addView(tab, params);
            if (on) chosen = tab;
        }
        if (chosen != null) {
            final View lit = chosen;
            final HorizontalScrollView row = tabScroll;
            // A row not drawn yet (the page opening on the category it was left on, a new language) starts
            // on the chosen tab; a tap or L / R glides there.
            final boolean jump = !row.isLaidOut();
            if (onTabs) lit.requestFocus();
            // Posted: the new tabs have no place until the next layout. The chosen one goes to the middle,
            // so a neighbour shows on each side; at either end the row stops at its padding, so the first
            // and last tabs show whole.
            row.post(() -> {
                if (lit.getParent() == null) return;  // a quicker L / R drew the tabs again; its post scrolls
                final int x = lit.getLeft() + lit.getWidth() / 2 - row.getWidth() / 2;
                if (jump) row.scrollTo(x, 0);
                else row.smoothScrollTo(x, 0);
            });
        }
    }

    private int dp(int value) {
        return Look.dp(a, value);
    }
}
