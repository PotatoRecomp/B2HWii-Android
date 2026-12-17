package com.shiinobu.basara;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * A dialog as an ImGui window over the dimmed screen: a title bar, then text and content rows, then
 * the buttons. Short buttons sit side by side at the bottom right (the first one added on the right);
 * a button with a line under its name gets a full-width row of its own.
 *
 * On the start screen (LauncherActivity), and over the in-game menu that shares its look, the same sheet
 * takes the launcher's look instead (Look, docs-ui/DESIGN.md §5): a bottom sheet with a gold top edge on a
 * portrait screen, a centred card on a landscape one, the title in the heading font. Two or three short
 * buttons share one row, the first added (the confirm) on the right; longer ones and those with a line
 * under their name stack full width, 48 dp each.
 */
final class Sheet {
    private final Activity activity;
    private final Dialog dialog;
    private final LinearLayout body;
    private final LinearLayout actions;
    private LinearLayout bar;
    private ScrollView scroll;
    private final LinearLayout window;
    private final LinearLayout inner;
    /** The launcher's look (Look) instead of ImGui's. */
    private final boolean themed;
    /** A landscape screen: the themed sheet is a centred card instead of a bottom sheet. */
    private final boolean landscape;

    Sheet(Activity activity, String title, String subtitle) {
        this.activity = activity;
        themed = themed(activity);
        final android.util.DisplayMetrics metrics = activity.getResources().getDisplayMetrics();
        landscape = metrics.widthPixels > metrics.heightPixels;
        body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        if (subtitle != null) {
            body.addView(themed ? Look.text(activity, subtitle, 14, Look.TEXT2) : text(subtitle, 13, Ui.SECONDARY));
        }

        actions = new LinearLayout(activity);
        actions.setOrientation(LinearLayout.VERTICAL);

        inner = new LinearLayout(activity);
        inner.setOrientation(LinearLayout.VERTICAL);
        if (themed) inner.setPadding(dp(24), dp(4), dp(24), dp(20));
        else inner.setPadding(dp(10), dp(8), dp(10), dp(10));
        inner.addView(body);
        inner.addView(actions, matchWidth(0));
        scroll = new ScrollView(activity);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(inner);

        window = new LinearLayout(activity);
        window.setOrientation(LinearLayout.VERTICAL);
        if (themed) {
            window.setBackground(landscape ? Look.box(activity, Look.PANEL, Look.GOLD_DIM)
                    : Look.topEdge(activity, Look.PANEL, Look.GOLD));
            window.addView(themedTitle(title), matchWidth(0));
        } else {
            window.setBackground(Ui.box(activity, Ui.WINDOW, Ui.BORDER, 0));
            window.setPadding(1, 1, 1, 1);
            window.addView(Ui.titleBar(activity, title, null), matchWidth(0));
        }
        window.addView(scroll, matchWidth(0));

        dialog = new Dialog(activity);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setContentView(window);
        final Window w = dialog.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            final int screen = activity.getResources().getDisplayMetrics().widthPixels;
            if (themed && landscape) {
                // A centred card on a landscape screen (the game's menu, a pass-through): a short screen
                // keeps the content in view instead of a sheet rising from the bottom edge.
                w.setDimAmount(0.72f);
                w.setGravity(Gravity.CENTER);
                w.setLayout(Math.min(Math.round(screen * 0.9f), dp(520)), WindowManager.LayoutParams.WRAP_CONTENT);
            } else if (themed) {
                // A bottom sheet across a portrait phone, a readable width on a tablet.
                w.setDimAmount(0.72f);
                w.setGravity(Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
                w.setLayout(Math.min(screen, dp(560)), WindowManager.LayoutParams.WRAP_CONTENT);
            } else {
                w.setDimAmount(0.65f);
                w.setLayout(Math.min(dp(520), Math.round(screen * 0.9f)), WindowManager.LayoutParams.WRAP_CONTENT);
            }
        }
        // The launcher keeps its bars (it shows them); the game's sheets keep the game full screen.
        if (!(activity instanceof LauncherActivity)) dialog.setOnShowListener(d -> SystemBars.hide(w));
    }

    /** Sheets on the start screen, and those the in-game menu opens, take the launcher's look. */
    private static boolean themed(Activity activity) {
        return Ui.launcher(activity);
    }

    /** The bottom sheet's grip and title. */
    private View themedTitle(String title) {
        final LinearLayout top = new LinearLayout(activity);
        top.setOrientation(LinearLayout.VERTICAL);
        top.setPadding(dp(24), dp(landscape ? 18 : 12), dp(24), dp(10));
        if (!landscape) {
            // The bottom sheet's grip (a centred card has none).
            final View grip = new View(activity);
            grip.setBackgroundColor(Look.BORDER);
            final LinearLayout.LayoutParams gripParams = new LinearLayout.LayoutParams(dp(36), dp(4));
            gripParams.gravity = Gravity.CENTER_HORIZONTAL;
            gripParams.bottomMargin = dp(12);
            top.addView(grip, gripParams);
        }
        top.addView(Look.heading(activity, title, 20), matchWidth(0));
        return top;
    }

    /** A step: its mark ("1", "?", "!") dim before a line, and text under it. */
    Sheet step(String mark, String title, String about) {
        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        final String shown = mark.length() == 1 && Character.isDigit(mark.charAt(0)) ? mark + "." : mark;
        final LinearLayout words = new LinearLayout(activity);
        words.setOrientation(LinearLayout.VERTICAL);
        if (themed) {
            row.setPadding(dp(12), dp(10), dp(12), dp(10));
            row.setBackground(Look.box(activity, Look.PANEL_HI, Look.BORDER));
            row.addView(Look.bold(activity, shown, 14, Look.GOLD_LIGHT),
                    new LinearLayout.LayoutParams(dp(22), LinearLayout.LayoutParams.WRAP_CONTENT));
            words.addView(Look.bold(activity, title, 14, Look.WASHI));
            if (about != null) words.addView(Look.text(activity, about, 13, Look.MUTED));
        } else {
            row.setPadding(dp(8), dp(6), dp(8), dp(6));
            row.setBackgroundColor(Ui.FRAME);
            row.addView(text(shown, 13, Ui.GRAB_ON), new LinearLayout.LayoutParams(dp(18), LinearLayout.LayoutParams.WRAP_CONTENT));
            words.addView(text(title, 13, Ui.TEXT));
            if (about != null) words.addView(text(about, 12, Ui.MUTED));
        }
        row.addView(words, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        body.addView(row, matchWidth(dp(themed ? 8 : 6)));
        return this;
    }

    /** A dim heading between groups. */
    Sheet heading(String title) {
        if (themed) {
            final TextView view = Look.label(activity, title);
            view.setPadding(0, dp(14), 0, dp(4));
            body.addView(view);
            body.addView(Look.rule(activity, Look.BORDER));
            return this;
        }
        final TextView view = Ui.caption(activity, title);
        view.setPadding(0, dp(10), 0, 0);
        body.addView(view);
        body.addView(Ui.line(activity));
        return this;
    }

    /** A warning: red text in a frame. */
    Sheet warning(String title, String about) {
        body.addView(warningBox(activity, title, about), matchWidth(dp(6)));
        return this;
    }

    /** The warning frame, shared with other screens. */
    static LinearLayout warningBox(Activity activity, String title, String about) {
        final LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        if (themed(activity)) {
            box.setPadding(Look.dp(activity, 12), Look.dp(activity, 10), Look.dp(activity, 12), Look.dp(activity, 10));
            box.setBackground(Look.box(activity, Look.PANEL_LOW, Look.ERROR_EDGE));
            box.addView(Look.bold(activity, "! " + title, 14, Look.ERROR));
            if (about != null) box.addView(Look.text(activity, about, 13, Look.TEXT2));
            return box;
        }
        box.setPadding(Ui.dp(activity, 8), Ui.dp(activity, 6), Ui.dp(activity, 8), Ui.dp(activity, 6));
        box.setBackground(Ui.box(activity, Ui.FRAME, 0, 0));
        box.addView(Ui.text(activity, "! " + title, 13, WARNING_TEXT));
        if (about != null) box.addView(Ui.text(activity, about, 12, Ui.SECONDARY));
        return box;
    }

    static final int WARNING_FILL = Ui.FRAME;
    static final int WARNING_TEXT = Ui.DANGER_TEXT;

    /** Keeps the buttons in view under the content: only what is above them scrolls (a long list). */
    Sheet pinActions() {
        window.removeView(scroll);
        scroll.removeView(inner);
        inner.removeView(body);
        inner.removeView(actions);
        scroll = new ScrollView(activity);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(body);
        inner.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        inner.addView(actions, matchWidth(0));
        window.addView(inner, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        return this;
    }

    /** Any view in the body (a progress bar, a list). */
    Sheet view(View view) {
        body.addView(view, matchWidth(dp(themed ? 10 : 6)));
        return this;
    }

    /** A wrapped text paragraph. */
    Sheet paragraph(String value) {
        final TextView view = themed ? Look.text(activity, value, 14, Look.WASHI) : text(value, 13, Ui.TEXT);
        view.setPadding(0, dp(themed ? 8 : 6), 0, 0);
        body.addView(view);
        return this;
    }

    /** False: Back and taps outside do nothing (work in progress). */
    Sheet cancelable(boolean cancelable) {
        dialog.setCancelable(cancelable);
        dialog.setCanceledOnTouchOutside(cancelable);
        return this;
    }

    void scrollToTop() {
        scroll.scrollTo(0, 0);
    }

    void dismiss() {
        dialog.dismiss();
    }

    /**
     * A button that keeps the sheet open: `run` gets its label, to change it (e.g. "Stopping…").
     * Returns the button, so it can be disabled.
     */
    View actionStay(String label, boolean danger, java.util.function.Consumer<TextView> run) {
        final TextView button = button(label, false, danger);
        button.setOnClickListener(v -> run.accept(button));
        addToBar(button);
        return button;
    }

    /** Plain dim text, such as the version. */
    Sheet note(String value) {
        final TextView view = themed ? Look.text(activity, value, 12, Look.MUTED) : text(value, 11, Ui.MUTED);
        view.setPadding(0, dp(8), 0, 0);
        body.addView(view);
        return this;
    }

    /** A button: `primary` in the brighter blue, `danger` with red text. */
    Sheet action(String label, String about, boolean primary, boolean danger, Runnable run) {
        final View.OnClickListener click = v -> {
            dialog.dismiss();
            if (run != null) run.run();
        };
        if (about == null) {
            final TextView button = button(label, primary, danger);
            button.setOnClickListener(click);
            addToBar(button);
            return this;
        }
        // With a line under it: a full-width button of its own, above the short ones.
        final LinearLayout button = new LinearLayout(activity);
        button.setOrientation(LinearLayout.VERTICAL);
        button.setClickable(true);
        button.setOnClickListener(click);
        if (themed) {
            button.setPadding(dp(14), dp(10), dp(14), dp(10));
            button.setMinimumHeight(dp(Look.TOUCH));
            button.setBackground(Look.touch(activity, primary ? Look.CRIMSON : Look.PANEL_HI,
                    primary ? Look.GOLD : Look.BORDER));
            Look.focusable(button, click);
            button.addView(Look.bold(activity, label, 15, danger ? Look.ERROR : Look.WASHI));
            button.addView(Look.text(activity, about, 12, primary ? Look.GOLD_LIGHT : Look.MUTED));
        } else {
            button.setPadding(dp(10), dp(6), dp(10), dp(6));
            button.setBackground(Ui.touchBox(activity, primary ? Ui.BUTTON_ON : Ui.BUTTON, 0, 0));
            button.addView(text(label, 13, danger ? WARNING_TEXT : Ui.TEXT));
            button.addView(text(about, 11, primary ? Color.argb(210, 255, 255, 255) : Ui.SECONDARY));
        }
        actions.addView(button, bar == null ? actions.getChildCount() : actions.indexOfChild(bar),
                matchWidth(dp(themed ? 8 : 4)));
        return this;
    }

    /** Kept for older callers: the buttons already share a row when they are short. */
    Sheet horizontal() {
        dialog.setCanceledOnTouchOutside(false);
        return this;
    }

    /** Back (or tapping outside) closes it as if this ran; null closes it and does nothing more. */
    Sheet onCancel(Runnable run) {
        // The in-game Restart button passes null (GameActivity.confirmRestart): Back then crashed
        // the game (tester report, itel A666LN, 2026-11-08).
        dialog.setOnCancelListener(d -> {
            if (run != null) run.run();
        });
        return this;
    }

    /**
     * Gamepad input goes to `keys` first, and stick, trigger and hat moves to `motion`, before the
     * sheet's own buttons see them; each returns true for an event it took.
     */
    Sheet onGamepad(android.content.DialogInterface.OnKeyListener keys,
                    java.util.function.Predicate<android.view.MotionEvent> motion) {
        dialog.setOnKeyListener(keys);
        final Window window = dialog.getWindow();
        if (window != null && motion != null) {
            // A motion event only reaches a focused view, so it is taken at the window instead.
            final Window.Callback inner = window.getCallback();
            window.setCallback((Window.Callback) java.lang.reflect.Proxy.newProxyInstance(
                    Window.Callback.class.getClassLoader(), new Class<?>[] {Window.Callback.class},
                    (proxy, method, args) -> {
                        if (method.getName().equals("dispatchGenericMotionEvent")
                                && motion.test((android.view.MotionEvent) args[0])) {
                            return true;
                        }
                        try {
                            return method.invoke(inner, args);
                        } catch (java.lang.reflect.InvocationTargetException e) {
                            throw e.getCause();
                        }
                    }));
        }
        return this;
    }

    Sheet onDismiss(Runnable run) {
        dialog.setOnDismissListener(d -> {
            if (run != null) run.run();
        });
        return this;
    }

    void show() {
        if (themed) arrangeBar();
        dialog.show();
    }

    /**
     * Two or three short buttons (Cancel / Restart, Open / Cancel): one row in equal shares, the first added
     * (the confirm, by this class's habit) at the right end where the thumb and the eye end. Longer labels
     * keep the stacked column.
     */
    private void arrangeBar() {
        if (bar == null || bar.getOrientation() == LinearLayout.HORIZONTAL) return;
        final int n = bar.getChildCount();
        if (n < 2 || n > 3) return;
        final View[] buttons = new View[n];
        for (int i = 0; i < n; ++i) {
            buttons[i] = bar.getChildAt(i);
            if (!(buttons[i] instanceof TextView) || ((TextView) buttons[i]).getText().length() > (n == 2 ? 18 : 11)) return;
        }
        bar.removeAllViews();
        bar.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = n - 1; i >= 0; --i) {
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
            if (bar.getChildCount() > 0) params.leftMargin = dp(10);
            ((TextView) buttons[i]).setMinHeight(dp(52));
            bar.addView(buttons[i], params);
        }
    }

    // --- pieces --------------------------------------------------------------------------------

    /**
     * The row of short buttons at the bottom right, under a separator; the newest goes on the left. In
     * the launcher's look each is a full-width button under the one before it.
     */
    private void addToBar(View button) {
        if (themed) {
            if (bar == null) {
                bar = new LinearLayout(activity);
                bar.setOrientation(LinearLayout.VERTICAL);
                actions.addView(bar, matchWidth(dp(8)));
            }
            bar.addView(button, matchWidth(bar.getChildCount() == 0 ? 0 : dp(8)));
            return;
        }
        if (bar == null) {
            actions.addView(Ui.line(activity));
            bar = new LinearLayout(activity);
            bar.setOrientation(LinearLayout.HORIZONTAL);
            bar.setGravity(Gravity.END);
            actions.addView(bar, matchWidth(0));
        }
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, dp(30));
        params.leftMargin = dp(4);
        bar.addView(button, 0, params);
    }

    private TextView button(String label, boolean primary, boolean danger) {
        if (themed) {
            final TextView button = primary ? Look.primary(activity, label, null)
                    : Look.outline(activity, label, danger ? Look.ERROR : Look.TEXT2, danger ? Look.ERROR_EDGE : Look.BORDER, null);
            button.setMinHeight(dp(primary ? 52 : Look.TOUCH));
            return button;
        }
        final TextView button = text(label.toUpperCase(java.util.Locale.ROOT), 13, danger ? WARNING_TEXT : Ui.TEXT);
        button.setGravity(Gravity.CENTER);
        button.setSingleLine(true);
        button.setMinWidth(dp(80));
        button.setPadding(dp(10), 0, dp(10), 0);
        button.setBackground(Ui.touchBox(activity, primary ? Ui.BUTTON_ON : Ui.BUTTON, 0, 0));
        button.setClickable(true);
        return button;
    }

    private TextView text(String value, int sp, int color) {
        return Ui.text(activity, value, sp, color);
    }

    private static LinearLayout.LayoutParams matchWidth(int topMargin) {
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        params.topMargin = topMargin;
        return params;
    }

    private int dp(int value) {
        return Math.round(value * activity.getResources().getDisplayMetrics().density);
    }
}
