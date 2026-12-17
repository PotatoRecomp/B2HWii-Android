package com.shiinobu.basara;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

/**
 * The touch layout editor's panel, over the paused game: what is selected, its size (or every
 * control's), the controls' opacity, the left stick's mode, Reset, Cancel and Save. The controls
 * themselves are dragged and pinched on TouchControlsView. The panel sits at the top and moves to the
 * bottom when the selected control is under it, and fades while a control is being dragged. Opacity goes
 * down to 0%: invisible in play, every control still working, for a player who knows the layout by heart
 * (the gear stays as a faint outline, the way to the menu). The panel takes the menus' look (Look,
 * docs-ui/DESIGN.md §6): 48 dp buttons, Save as the crimson one.
 */
final class LayoutEditor implements TouchControlsView.EditListener {
    interface Host {
        AppSettings settings();
        /** The editor closed (saved or cancelled): the game can carry on. */
        void onEditorClosed();
    }

    private static final int SIZE_MIN = Math.round(TouchControlsView.MIN_SCALE * 100);
    private static final int SIZE_MAX = Math.round(TouchControlsView.MAX_SCALE * 100);
    private static final int OPACITY_MIN = 0, OPACITY_MAX = 100, STEP = 5;

    private final Activity activity;
    private final TouchControlsView touch;
    private final Host host;
    private final FrameLayout root;
    private final LinearLayout panel;
    private final TextView selection, sizeValue, opacityValue, invisibleNote, stickChip, resetChip;
    private final SeekBar size, opacity;
    private boolean open, atBottom, quiet;
    private String savedLayout = "";
    private boolean savedFixed;
    private float savedOpacity = 0.6f;

    LayoutEditor(Activity activity, TouchControlsView touch, Host host) {
        this.activity = activity;
        this.touch = touch;
        this.host = host;
        root = new FrameLayout(activity);  // not clickable: touches off the panel reach the controls
        root.setVisibility(View.GONE);

        panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(16), dp(8), dp(12), dp(10));
        panel.setBackground(Look.box(activity, 0xF216110F, Look.GOLD_DIM));
        panel.setElevation(dp(6));
        panel.setClickable(true);

        // 1: title, what is selected, how it works.
        final LinearLayout head = new LinearLayout(activity);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.addView(new Look.Glyph(activity, Look.Glyph.MOVE, Look.GOLD, 1.75f), new LinearLayout.LayoutParams(dp(18), dp(18)));
        final TextView title = Look.heading(activity, Tr.t("Edit Layout"), 16);
        head.addView(title, margins(dp(10), 0));
        selection = Look.bold(activity, "", 12, Look.GOLD_LIGHT);
        selection.setSingleLine(true);
        selection.setPadding(dp(10), dp(3), dp(10), dp(3));
        selection.setBackground(Look.box(activity, Look.PANEL_HI, Look.BORDER));
        head.addView(selection, margins(dp(10), 0));
        final TextView hint = Look.text(activity, Tr.t("Drag to move · Pinch to resize"), 11, Look.MUTED);
        hint.setGravity(Gravity.END);
        hint.setSingleLine(true);
        hint.setEllipsize(android.text.TextUtils.TruncateAt.END);
        head.addView(hint, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        // Moves the panel between the top and the bottom, off whatever it covers.
        final TextView swap = chip("⇅", v -> place(!atBottom));
        swap.setTextSize(16);
        swap.setMinWidth(dp(Look.TOUCH));
        swap.setContentDescription(Tr.t("Move panel"));
        head.addView(swap, margins(dp(8), 0));
        panel.addView(head, Ui.matchWidth(0));

        // 2: size and opacity side by side.
        final LinearLayout sliders = new LinearLayout(activity);
        sliders.setGravity(Gravity.CENTER_VERTICAL);
        size = slider(SIZE_MIN, SIZE_MAX);
        sizeValue = value();
        opacity = slider(OPACITY_MIN, OPACITY_MAX);
        opacityValue = value();
        sliders.addView(sliderGroup(Tr.t("Size"), size, sizeValue), new LinearLayout.LayoutParams(0,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final LinearLayout.LayoutParams second = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        second.leftMargin = dp(16);
        sliders.addView(sliderGroup(Tr.t("Opacity"), opacity, opacityValue), second);
        panel.addView(sliders, Ui.matchWidth(dp(8)));
        // Only at 0%: the controls vanish in play, so say they still work and why they still show here.
        invisibleNote = Look.text(activity, Tr.t("0%: invisible while playing, but every control still works and "
                + "the gear stays as a faint outline. Shown faintly here so you can arrange them."), 12, Look.MUTED);
        invisibleNote.setVisibility(View.GONE);
        panel.addView(invisibleNote, Ui.matchWidth(dp(4)));
        size.setOnSeekBarChangeListener(new Listener() {
            @Override public void onProgressChanged(SeekBar bar, int progress, boolean fromUser) {
                final int percent = SIZE_MIN + progress * STEP;
                sizeValue.setText(percent + "%");
                if (!fromUser || quiet) return;
                applySize(percent);
            }
        });
        opacity.setOnSeekBarChangeListener(new Listener() {
            @Override public void onProgressChanged(SeekBar bar, int progress, boolean fromUser) {
                final int percent = OPACITY_MIN + progress * STEP;
                showOpacity(percent);
                if (fromUser) touch.setOpacity(percent / 100f);
            }
        });

        // 3: stick mode and resets on the left, Cancel and Save on the right.
        final LinearLayout actions = new LinearLayout(activity);
        actions.setGravity(Gravity.CENTER_VERTICAL);
        final Ui.FlowLayout chips = new Ui.FlowLayout(activity, dp(6));
        stickChip = chip("", v -> {
            touch.setFixedStick(!touch.fixedStick());
            refresh();
        });
        chips.addView(stickChip);
        resetChip = chip(Tr.t("Reset Control"), v -> {
            final String key = touch.selected();
            if (key == null) return;
            touch.resetElement(key);
            refresh();
        });
        chips.addView(resetChip);
        chips.addView(chip(Tr.t("Reset All"), v -> {
            touch.resetElement(null);
            touch.beginScaleAll();
            refresh();
        }));
        actions.addView(chips, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final TextView cancelButton = Look.outline(activity, Tr.t("Cancel"), Look.TEXT2, Look.BORDER, v -> cancel());
        cancelButton.setMinWidth(dp(88));
        actions.addView(cancelButton, margins(dp(8), 0));
        final TextView saveButton = Look.primary(activity, Tr.t("Save"), v -> save());
        saveButton.setMinHeight(dp(Look.TOUCH));
        saveButton.setMinWidth(dp(96));
        actions.addView(saveButton, margins(dp(8), 0));
        panel.addView(actions, Ui.matchWidth(dp(6)));

        root.addView(panel, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.CENTER_HORIZONTAL));
        activity.addContentView(root, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        touch.setEditListener(this);
    }

    boolean isOpen() { return open; }

    /** Opens over the game, which the host has paused; what is saved now is what Cancel goes back to. */
    void open() {
        final AppSettings settings = host.settings();
        savedLayout = settings.touchLayout();
        savedFixed = settings.fixedStick();
        savedOpacity = settings.touchOpacity();
        touch.setOpacity(savedOpacity);
        touch.setFixedStick(savedFixed);
        touch.setEditMode(true);
        touch.beginScaleAll();
        final int width = Math.min(dp(680), Math.round(activity.getResources().getDisplayMetrics().widthPixels * 0.8f));
        panel.getLayoutParams().width = width;
        place(false);
        panel.setAlpha(1f);
        root.setVisibility(View.VISIBLE);
        open = true;
        refresh();
    }

    void save() {
        if (!open) return;
        final AppSettings settings = host.settings();
        settings.setTouchLayout(touch.layout());
        settings.setFixedStick(touch.fixedStick());
        settings.setTouchOpacity(touch.opacity());
        close();
    }

    void cancel() {
        if (!open) return;
        touch.setEditMode(false);
        touch.setLayout(savedLayout);
        touch.setFixedStick(savedFixed);
        touch.setOpacity(savedOpacity);
        close();
    }

    private void close() {
        open = false;
        touch.setEditMode(false);
        root.setVisibility(View.GONE);
        host.onEditorClosed();
    }

    @Override
    public void onEditSelect(String key) {
        if (key == null) touch.beginScaleAll();  // the size slider scales everything from here
        refresh();
        if (key != null) placeAwayFrom(key);
    }

    @Override
    public void onEditDrag(boolean active) {
        panel.animate().alpha(active ? 0.15f : 1f).setDuration(120).start();
        if (!active && touch.selected() != null) placeAwayFrom(touch.selected());
    }

    @Override
    public void onEditScaled(String key) {
        showSize(Math.round(touch.scaleOf(key) * 100));
    }

    /** Size: the selected control's, or every control's together (relative, from 100%). */
    private void applySize(int percent) {
        final String key = touch.selected();
        if (key != null) touch.setScale(key, percent / 100f);
        else touch.scaleAll(percent / 100f);
    }

    private void refresh() {
        final String key = touch.selected();
        selection.setText(key != null ? TouchControlsView.nameOf(key) : Tr.t("All Controls"));
        showSize(key != null ? Math.round(touch.scaleOf(key) * 100) : 100);
        quiet = true;
        final int percent = Math.max(OPACITY_MIN, Math.min(OPACITY_MAX, Math.round(touch.opacity() * 100)));
        opacity.setProgress((percent - OPACITY_MIN) / STEP);
        quiet = false;
        showOpacity(percent);  // setProgress stays silent when the bar is already there (0% on a new bar)
        stickChip.setText(touch.fixedStick() ? Tr.t("Left Stick: Fixed") : Tr.t("Left Stick: Floating"));
        resetChip.setEnabled(key != null);
        resetChip.setAlpha(key != null ? 1f : 0.4f);
    }

    private void showOpacity(int percent) {
        opacityValue.setText(percent + "%");
        invisibleNote.setVisibility(percent == 0 ? View.VISIBLE : View.GONE);
    }

    private void showSize(int percent) {
        quiet = true;
        size.setProgress((Math.max(SIZE_MIN, Math.min(SIZE_MAX, percent)) - SIZE_MIN) / STEP);
        sizeValue.setText(percent + "%");
        quiet = false;
    }

    /** Top, unless the control sits under the panel there: then the bottom (and back). */
    private void placeAwayFrom(String key) {
        if (panel.getHeight() == 0) return;
        final float[] b = touch.bounds(key);
        final int w = root.getWidth(), h = root.getHeight(), pw = panel.getWidth(), ph = panel.getHeight();
        final float left = (w - pw) / 2f, right = left + pw;
        final boolean underTop = b[0] + b[2] > left && b[0] - b[2] < right && b[1] - b[2] < dp(8) + ph;
        final boolean underBottom = b[0] + b[2] > left && b[0] - b[2] < right && b[1] + b[2] > h - dp(8) - ph;
        if (!atBottom && underTop) place(true);
        else if (atBottom && underBottom) place(false);
    }

    private void place(boolean bottom) {
        atBottom = bottom;
        final FrameLayout.LayoutParams params = (FrameLayout.LayoutParams) panel.getLayoutParams();
        params.gravity = (bottom ? Gravity.BOTTOM : Gravity.TOP) | Gravity.CENTER_HORIZONTAL;
        params.topMargin = params.bottomMargin = dp(8);
        panel.setLayoutParams(params);
    }

    private LinearLayout sliderGroup(String label, SeekBar bar, TextView value) {
        final LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        final TextView name = Look.label(activity, label);
        name.setPadding(0, 0, 0, 0);
        row.addView(name);
        final LinearLayout.LayoutParams minus = new LinearLayout.LayoutParams(dp(40), dp(Look.TOUCH));
        minus.leftMargin = dp(6);
        row.addView(stepButton("−", bar, -1), minus);
        row.addView(bar, new LinearLayout.LayoutParams(0, dp(Look.TOUCH), 1f));
        row.addView(stepButton("+", bar, 1), new LinearLayout.LayoutParams(dp(40), dp(Look.TOUCH)));
        row.addView(value, margins(dp(4), 0));
        return row;
    }

    /** A round − or + beside a slider: one step, for exact sizes without a steady finger. */
    private TextView stepButton(String sign, SeekBar bar, int direction) {
        final TextView b = Look.bold(activity, sign, 18, Look.TEXT2);
        b.setGravity(Gravity.CENTER);
        b.setBackground(Look.touchInset(activity, Look.PANEL, Look.BORDER, 6));
        b.setContentDescription(direction < 0 ? Tr.t("Less") : Tr.t("More"));
        b.setLayoutParams(new LinearLayout.LayoutParams(dp(40), dp(Look.TOUCH)));
        Look.focusable(b, null);
        b.setOnClickListener(v -> {
            final int next = Math.max(0, Math.min(bar.getMax(), bar.getProgress() + direction));
            if (next == bar.getProgress()) return;
            bar.setProgress(next);
            if (bar == size) applySize(SIZE_MIN + next * STEP);
            else touch.setOpacity((OPACITY_MIN + next * STEP) / 100f);
        });
        return b;
    }

    private SeekBar slider(int min, int max) {
        final SeekBar bar = new SeekBar(activity);
        bar.setMax((max - min) / STEP);
        bar.setProgressTintList(ColorStateList.valueOf(Look.GOLD));
        bar.setThumbTintList(ColorStateList.valueOf(Look.GOLD_LIGHT));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(Look.BORDER));
        return bar;
    }

    private TextView value() {
        final TextView v = Look.bold(activity, "", 13, Look.GOLD_LIGHT);
        v.setGravity(Gravity.END);
        v.setMinWidth(dp(40));
        return v;
    }

    private TextView chip(String label, View.OnClickListener onClick) {
        // Drawn 36 dp tall, 48 to touch (Look.small).
        return Look.small(activity, label, Look.TEXT2, Look.BORDER, onClick);
    }

    private LinearLayout.LayoutParams margins(int left, int top) {
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        params.leftMargin = left;
        params.topMargin = top;
        return params;
    }

    private int dp(float value) { return Ui.dp(activity, value); }

    private abstract static class Listener implements SeekBar.OnSeekBarChangeListener {
        @Override public void onStartTrackingTouch(SeekBar bar) {}
        @Override public void onStopTrackingTouch(SeekBar bar) {}
    }
}
