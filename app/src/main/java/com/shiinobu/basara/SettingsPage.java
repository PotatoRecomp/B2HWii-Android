package com.shiinobu.basara;

import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * Settings from the start screen (docs-ui/DESIGN.md §3). On a phone: the categories as a list (kanji,
 * name, one line, chevron), and a category's rows on a page of their own; Back, the header's arrow and B
 * go from the rows to the list and from the list to the start screen. On a screen 600 dp or wider: the
 * list on the left and the open category's rows beside it. L1 / R1 step through the categories wherever
 * rows show. The rows are drawn by the same SettingsMenu the game's menu uses. Help and Log is the same
 * page with one category and no list.
 */
final class SettingsPage {
    private final LauncherActivity a;
    private final SettingsMenu menu;
    private final int[] sections;
    private final boolean help;
    private final Runnable back;
    /** Two panes (a wide screen): the list stays beside the rows. */
    private final boolean wide;
    /** Opened on a category directly (a start screen tile, Mods): Back from its rows goes back there. */
    private final boolean direct;
    /** The list is on screen (a phone); the rows otherwise. */
    private boolean listShown;
    private final LinearLayout rows;
    private LinearLayout list;
    private ScrollView rowsScroll, listScroll;
    private TextView mark, title, about;
    private View listPage, detailPage;
    private FrameLayout view;

    /** The categories' kanji (表示 Display ... 系統 System), here and in the game's menu. */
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

    /** `section` below 0: the list first (a phone), the first category beside it (a wide screen). */
    SettingsPage(LauncherActivity activity, int section, boolean help, SettingsMenu.SystemRows systemRows, Runnable back) {
        this(activity, section, help, systemRows, back, section >= 0 && !help);
    }

    private SettingsPage(LauncherActivity activity, int section, boolean help, SettingsMenu.SystemRows systemRows,
            Runnable back, boolean direct) {
        a = activity;
        this.help = help;
        this.back = back;
        wide = !help && Look.wide(activity);
        this.direct = direct;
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
            // The list, headers and footer in the new language, on the same category.
            final boolean onList = listShown;
            build();
            select(menu.section());
            if (onList) showList(false);
            a.replaceSettingsView(this);
        });
        build();
        if (help) {
            select(SettingsMenu.SYSTEM);
        } else if (section >= 0) {
            select(section);
        } else if (wide) {
            select(sections[0]);
        } else {
            menu.show(sections[0]);  // drawn once, so redraw() has a category
            showList(false);
        }
    }

    View view() {
        return view;
    }

    /** The same page for a screen that turned (two panes or one): on the same category, or on the list. */
    SettingsPage turned() {
        return new SettingsPage(a, listShown ? -1 : menu.section(), help, menu.systemRows, back, direct);
    }

    /** Draws the open category again (a value changed elsewhere: a driver, an import). */
    void redraw() {
        menu.show(menu.section());
        if (list != null) fillList();
    }

    /** The next (1) or previous (-1) category: L1 and R1 on a gamepad, while rows show. */
    void step(int by) {
        if (help || listShown) return;
        int at = 0;
        for (int i = 0; i < sections.length; ++i) if (sections[i] == menu.section()) at = i;
        final int to = Math.max(0, Math.min(sections.length - 1, at + by));
        if (sections[to] != menu.section()) select(sections[to]);
    }

    /**
     * Back (the phone's, B, the header's arrow): from a category's rows to the list on a phone. False when
     * the page has nothing to go back to itself (the start screen takes it).
     */
    boolean onBack() {
        if (help || wide || listShown || direct) return false;
        showList(true);
        return true;
    }

    private void goBack() {
        if (!onBack()) back.run();
    }

    private void build() {
        if (rows.getParent() != null) ((ViewGroup) rows.getParent()).removeView(rows);  // a rebuild (new language)
        view = new FrameLayout(a);
        detailPage = detailPage();
        if (help) {
            view.addView(detailPage, match());
            return;
        }
        listPage = listPage();
        if (wide) {
            final LinearLayout panes = new LinearLayout(a);
            final int listDp = Math.max(260, Math.min(320, Math.round(a.getResources().getDisplayMetrics().widthPixels
                    / a.getResources().getDisplayMetrics().density * 0.34f)));
            panes.addView(listPage, new LinearLayout.LayoutParams(dp(listDp), ViewGroup.LayoutParams.MATCH_PARENT));
            final View edge = new View(a);
            edge.setBackgroundColor(Look.BORDER);
            panes.addView(edge, new LinearLayout.LayoutParams(Math.max(1, dp(1)), ViewGroup.LayoutParams.MATCH_PARENT));
            panes.addView(detailPage, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
            view.addView(panes, match());
        } else {
            view.addView(listPage, match());
            view.addView(detailPage, match());
        }
    }

    /** The list: a header, then a row a category. */
    private View listPage() {
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(wide ? 16 : 20), dp(16), dp(wide ? 16 : 20), dp(12));
        if (wide) page.setBackgroundColor(Look.PANEL_LOW);
        page.addView(Look.header(a, Tr.t("Settings"), "設定", v -> back.run()), Ui.matchWidth(0));
        list = new LinearLayout(a);
        list.setOrientation(LinearLayout.VERTICAL);
        listScroll = scroller();
        listScroll.addView(list);
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        params.topMargin = dp(14);
        params.leftMargin = -dp(8);
        params.rightMargin = -dp(8);
        page.addView(listScroll, params);
        if (!wide) page.addView(footer(), Ui.matchWidth(dp(10)));
        fillList();
        return page;
    }

    private void fillList() {
        list.removeAllViews();
        for (int id : sections) {
            final boolean chosen = wide && id == menu.section();
            final LinearLayout row = Look.navRow(a, kanji(id), null, SettingsMenu.name(id), about(id), chosen, !wide,
                    wide, v -> select(id));
            if (SettingsMenu.risky(id)) ((TextView) row.getChildAt(0)).setTextColor(Look.ERROR);
            row.setTag(id);
            list.addView(row, Ui.matchWidth(list.getChildCount() == 0 ? 0 : dp(wide ? 2 : 4)));
        }
    }

    /** A category's page: its header (with a back arrow on a phone), its rows, the footer. */
    private View detailPage() {
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setBackgroundColor(Look.INK);
        final int side = wide ? 24 : 20;
        page.setPadding(dp(side), dp(16), dp(side), dp(12));
        final LinearLayout head;
        if (wide) {
            head = new LinearLayout(a);
            head.setGravity(Gravity.CENTER_VERTICAL);
            title = Look.heading(a, "", 22);
            title.setSingleLine(true);
            head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            mark = Look.kanji(a, "", 14, Look.GOLD, false);
            mark.setLetterSpacing(0.2f);
            head.addView(mark);
            head.setMinimumHeight(dp(Look.TOUCH));
        } else {
            head = Look.header(a, "", "", v -> goBack());
            title = (TextView) head.getChildAt(1);
            mark = (TextView) head.getChildAt(2);
        }
        page.addView(head, Ui.matchWidth(0));
        about = Look.text(a, "", 12, Look.MUTED);
        about.setPadding(wide ? 0 : dp(Look.TOUCH + 10), 0, 0, 0);
        page.addView(about, Ui.matchWidth(dp(2)));
        final View rule = Look.rule(a, Look.BORDER);
        ((LinearLayout.LayoutParams) rule.getLayoutParams()).topMargin = dp(12);
        page.addView(rule);
        rowsScroll = scroller();
        rowsScroll.addView(rows, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        // The rows reach 8 dp past the page's edge so a focused or pressed row has room round its text.
        final LinearLayout.LayoutParams scrollParams = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        scrollParams.leftMargin = -dp(8);
        scrollParams.rightMargin = -dp(8);
        page.addView(rowsScroll, scrollParams);
        page.addView(footer(), Ui.matchWidth(dp(10)));
        return page;
    }

    /** "Saved automatically · RESTART = from the next game start", and L / R while a pad is connected. */
    private View footer() {
        final LinearLayout footer = new LinearLayout(a);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        final android.text.SpannableStringBuilder text = new android.text.SpannableStringBuilder(
                Tr.t("Saved automatically") + " · ");
        final int start = text.length();
        text.append(Tr.t("Restart").toUpperCase(java.util.Locale.ROOT));
        text.setSpan(new android.text.style.ForegroundColorSpan(Look.GOLD_LIGHT), start, text.length(), 0);
        text.append(" = ").append(Tr.t("from the next game start"));
        footer.addView(Look.text(a, text, 12, Look.MUTED),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (!help && Look.controllerConnected()) {
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            params.leftMargin = dp(10);
            footer.addView(Look.padHint(a, "L / R", Tr.t("Category")), params);
        }
        return footer;
    }

    /** The list on a phone; the gamepad's ring on the category that was open. */
    private void showList(boolean focus) {
        if (wide || help || listPage == null) return;
        listShown = true;
        fillList();
        listPage.setVisibility(View.VISIBLE);
        detailPage.setVisibility(View.GONE);
        if (focus && !view.isInTouchMode()) {
            for (int i = 0; i < list.getChildCount(); ++i) {
                final View row = list.getChildAt(i);
                if (Integer.valueOf(menu.section()).equals(row.getTag())) {
                    row.post(row::requestFocus);
                    break;
                }
            }
        }
    }

    /** Opens `section`: its heading and rows (and its row lit in a two-pane list). */
    void select(int section) {
        final boolean fromList = listShown;
        final boolean onList = list != null && list.hasFocus();
        menu.show(section);
        rowsScroll.scrollTo(0, 0);
        mark.setText(help ? "助" : kanji(section));
        title.setText(help ? Tr.t("Help and Log") : SettingsMenu.name(section));
        about.setText(help ? Tr.t("Send a log when something goes wrong") : about(section));
        about.setTextColor(SettingsMenu.risky(section) ? Look.ERROR : Look.MUTED);
        if (help) return;
        if (wide) {
            fillList();
            // A gamepad on the list stays on the row it opened.
            if (onList) {
                for (int i = 0; i < list.getChildCount(); ++i) {
                    if (Integer.valueOf(section).equals(list.getChildAt(i).getTag())) list.getChildAt(i).requestFocus();
                }
            }
            return;
        }
        listShown = false;
        listPage.setVisibility(View.GONE);
        detailPage.setVisibility(View.VISIBLE);
        // A gamepad that opened it from the list goes on to the first row.
        if (fromList && !view.isInTouchMode()) rows.post(() -> rows.requestFocus(View.FOCUS_DOWN));
    }

    private ScrollView scroller() {
        final ScrollView scroll = new ScrollView(a);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setVerticalFadingEdgeEnabled(true);
        scroll.setFadingEdgeLength(dp(24));
        return scroll;
    }

    private static FrameLayout.LayoutParams match() {
        return new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
    }

    private int dp(int value) {
        return Look.dp(a, value);
    }
}
