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

    /** The tabs' kanji, after the in-game menu mockup (表示 Display ... 系統 System). */
    private static String kanji(int section) {
        switch (section) {
            case SettingsMenu.DISPLAY: return "表示";
            case SettingsMenu.GRAPHICS: return "画質";
            case SettingsMenu.PERFORMANCE: return "性能";
            case SettingsMenu.CONTROLS: return "操作";
            case SettingsMenu.SAVE_DATA: return "記録";
            case SettingsMenu.CHEATS: return "秘技";
            case SettingsMenu.TEXTURES: return "絵";
            default: return "系統";
        }
    }

    /** The line under each category's name. */
    private static String about(int section) {
        switch (section) {
            case SettingsMenu.DISPLAY: return Tr.t("Picture shape, resolution and the overlay");
            case SettingsMenu.GRAPHICS: return Tr.t("Sharpness, renderer and GPU driver");
            case SettingsMenu.PERFORMANCE: return Tr.t("Smoothness and phone heat");
            case SettingsMenu.CONTROLS: return Tr.t("Gamepad, touch controls and camera");
            case SettingsMenu.SAVE_DATA: return Tr.t("Back up your save and bring it back");
            case SettingsMenu.CHEATS: return Tr.t("They change your save: back it up first");
            case SettingsMenu.TEXTURES: return Tr.t("Texture mods and HD textures");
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
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(20), dp(16), dp(20), dp(12));

        page.addView(Look.header(a, help ? Tr.t("Help and Log") : Tr.t("Settings"), help ? "助" : "設定",
                v -> back.run()));

        if (!help) {
            tabs = new LinearLayout(a);
            tabs.setGravity(Gravity.CENTER_VERTICAL);
            tabScroll = new HorizontalScrollView(a);
            tabScroll.setHorizontalScrollBarEnabled(false);
            tabScroll.addView(tabs);
            // The row runs to the screen's edge, so a cut tab shows there are more.
            final LinearLayout.LayoutParams tabParams = Ui.matchWidth(dp(12));
            tabParams.rightMargin = -dp(20);
            page.addView(tabScroll, tabParams);
        }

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
        page.addView(heading, Ui.matchWidth(dp(16)));
        final View rule = Look.rule(a, Look.BORDER);
        ((LinearLayout.LayoutParams) rule.getLayoutParams()).topMargin = dp(10);
        page.addView(rule);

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
        page.addView(rowsScroll, scrollParams);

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
        page.addView(footer, Ui.matchWidth(dp(10)));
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
            if (onTabs) lit.requestFocus();
            tabScroll.post(() -> tabScroll.smoothScrollTo(Math.max(0, lit.getLeft() - dp(40)), 0));
        }
    }

    private int dp(int value) {
        return Look.dp(a, value);
    }
}
