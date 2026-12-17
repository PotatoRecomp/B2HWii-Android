package com.shiinobu.basara;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.graphics.drawable.LayerDrawable;
import android.graphics.drawable.RippleDrawable;
import android.graphics.drawable.StateListDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The launcher's look, which the in-game menu (PauseMenu) shares; the game's other dialogs keep Ui's ImGui
 * look: ink, crimson and gold with washi-coloured text, after the mockups the owner approved on 2026-12-15.
 * Headings are set in Shippori Mincho B1, text in Zen Kaku Gothic New and the brush kanji in Yuji Syuku
 * (SIL OFL 1.1), bundled in assets/fonts as subsets of the Latin text and the few kanji the launcher and
 * the in-game menu draw; a font that fails to load falls back to the system serif or sans at the same sizes.
 *
 * Every control here is at least 48 dp tall to touch, and takes a gold focus ring for a gamepad or D-pad
 * (the ring only shows outside touch mode, as Android's own focus does).
 */
final class Look {
    private Look() {}

    // The palette of the mockups.
    static final int INK = 0xFF0B0908;          // page
    static final int PANEL = 0xFF16110F;        // cards, sheets
    static final int PANEL_HI = 0xFF1E1714;     // a chosen card, the banner
    static final int PANEL_LOW = 0xFF120E0C;    // a card that cannot be used
    static final int BORDER = 0xFF3A2E22;
    static final int RULE = 0xFF2A211B;         // lines between rows, switch track when off
    static final int RING_OFF = 0xFF6B5A44;     // an unchosen radio, a switch's edge when off
    static final int CRIMSON = 0xFFB3121F;
    static final int CRIMSON_DARK = 0xFF8E1520;
    static final int ERROR_EDGE = 0xFF5A1C20;
    static final int GOLD = 0xFFD4A84B;
    static final int GOLD_LIGHT = 0xFFF2D488;
    static final int GOLD_DIM = 0xFF8A6D33;
    static final int WASHI = 0xFFF4EBDD;        // text
    static final int TEXT2 = 0xFFCDBFA8;        // secondary text
    static final int MUTED = 0xFF9C8E7A;
    static final int OK = 0xFF6CC070;
    static final int ERROR = 0xFFE8414B;
    static final int BLUE = 0xFF2F5FB3;         // Masamune's blue, only in the banner

    // --- fonts --------------------------------------------------------------------------------

    private static Typeface heading, body, bold, brush;

    private static Typeface load(Context context, String file, Typeface fallback) {
        try {
            return Typeface.createFromAsset(context.getAssets(), "fonts/" + file);
        } catch (RuntimeException missing) {
            return fallback;
        }
    }

    /** Shippori Mincho B1 ExtraBold: titles, and the small gold kanji beside them. */
    static Typeface heading(Context context) {
        if (heading == null) heading = load(context, "ShipporiMinchoB1-ExtraBold.ttf", Typeface.create(Typeface.SERIF, Typeface.BOLD));
        return heading;
    }

    /** Zen Kaku Gothic New Regular: running text. */
    static Typeface body(Context context) {
        if (body == null) body = load(context, "ZenKakuGothicNew-Regular.ttf", Typeface.SANS_SERIF);
        return body;
    }

    /** Zen Kaku Gothic New Bold: names, buttons. */
    static Typeface bold(Context context) {
        if (bold == null) bold = load(context, "ZenKakuGothicNew-Bold.ttf", Typeface.DEFAULT_BOLD);
        return bold;
    }

    /** Yuji Syuku: the brush kanji (出陣, 音 ...), decoration only. */
    static Typeface brush(Context context) {
        if (brush == null) brush = load(context, "YujiSyuku-Regular.ttf", Typeface.SERIF);
        return brush;
    }

    // --- sizes --------------------------------------------------------------------------------

    static int dp(Context context, float value) {
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }

    /** The room every control takes to touch. */
    static final int TOUCH = 48;

    // --- text ---------------------------------------------------------------------------------

    static TextView text(Context context, CharSequence value, float sp, int color) {
        final TextView view = new TextView(context);
        view.setText(value);
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        view.setTextColor(color);
        view.setTypeface(body(context));
        // The Japanese fonts carry tall ascents for kana: without the extra padding the lines sit as
        // the mockup's line heights do.
        view.setIncludeFontPadding(false);
        view.setLineSpacing(dp(context, 3), 1f);
        return view;
    }

    static TextView bold(Context context, CharSequence value, float sp, int color) {
        final TextView view = text(context, value, sp, color);
        view.setTypeface(bold(context));
        return view;
    }

    static TextView heading(Context context, CharSequence value, float sp) {
        final TextView view = text(context, value, sp, WASHI);
        view.setTypeface(heading(context));
        view.setLineSpacing(0, 1.05f);
        return view;
    }

    /** Decorative kanji: Shippori (`brush` false) or Yuji Syuku; screen readers skip it. */
    static TextView kanji(Context context, String value, float sp, int color, boolean brush) {
        final TextView view = text(context, value, sp, color);
        view.setTypeface(brush ? brush(context) : heading(context));
        view.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        view.setLineSpacing(0, 1f);
        return view;
    }

    // --- surfaces -----------------------------------------------------------------------------

    /** A flat box with a one dp edge (none when `edge` is 0); square, as the mockups. */
    static GradientDrawable box(Context context, int fill, int edge) {
        final GradientDrawable shape = new GradientDrawable();
        shape.setColor(fill);
        if (edge != 0) shape.setStroke(Math.max(1, dp(context, 1)), edge);
        return shape;
    }

    /** `box` with a dashed edge: the hint cards. */
    static GradientDrawable dashed(Context context, int edge) {
        final GradientDrawable shape = new GradientDrawable();
        shape.setColor(Color.TRANSPARENT);
        shape.setStroke(Math.max(1, dp(context, 1)), edge, dp(context, 4), dp(context, 3));
        return shape;
    }

    /** `box`, with a gold ripple when pressed. */
    static Drawable touch(Context context, int fill, int edge) {
        return new RippleDrawable(ColorStateList.valueOf(Color.argb(56, 242, 212, 136)),
                box(context, fill, edge), box(context, Color.WHITE, 0));
    }

    /** `touch` drawn `insetDp` in from the top and bottom: a small-looking button with a full touch height. */
    static Drawable touchInset(Context context, int fill, int edge, int insetDp) {
        final int inset = dp(context, insetDp);
        return new RippleDrawable(ColorStateList.valueOf(Color.argb(56, 242, 212, 136)),
                new InsetDrawable(box(context, fill, edge), 0, inset, 0, inset),
                new InsetDrawable(box(context, Color.WHITE, 0), 0, inset, 0, inset));
    }

    /** The gold ring a gamepad's or D-pad's focus draws over a control. */
    static Drawable focusRing(Context context) {
        final StateListDrawable states = new StateListDrawable();
        final GradientDrawable ring = new GradientDrawable();
        ring.setColor(Color.TRANSPARENT);
        ring.setStroke(dp(context, 2), GOLD_LIGHT);
        states.addState(new int[] {android.R.attr.state_focused}, ring);
        states.addState(new int[0], new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
        return states;
    }

    /** Clickable, reachable with a gamepad, with the gold ring while focused. */
    static <T extends View> T focusable(T view, View.OnClickListener onClick) {
        view.setClickable(true);
        view.setFocusable(true);
        view.setForeground(focusRing(view.getContext()));
        if (onClick != null) view.setOnClickListener(onClick);
        return view;
    }

    /** A one dp line across. */
    static View rule(Context context, int color) {
        final View line = new View(context);
        line.setBackgroundColor(color);
        line.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                Math.max(1, dp(context, 1))));
        return line;
    }

    /** A card: the panel colour with an edge, padded 12 x 14 dp. */
    static LinearLayout card(Context context, boolean vertical) {
        final LinearLayout card = new LinearLayout(context);
        card.setOrientation(vertical ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
        if (!vertical) card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(dp(context, 14), dp(context, 12), dp(context, 14), dp(context, 12));
        card.setBackground(box(context, PANEL, BORDER));
        return card;
    }

    /** The dashed hint card with the info mark: "can be changed later" notes. */
    static LinearLayout hint(Context context, CharSequence value) {
        final LinearLayout card = new LinearLayout(context);
        card.setPadding(dp(context, 14), dp(context, 12), dp(context, 14), dp(context, 12));
        card.setBackground(dashed(context, BORDER));
        final Glyph mark = new Glyph(context, Glyph.INFO, GOLD, 1.75f);
        final LinearLayout.LayoutParams markParams = new LinearLayout.LayoutParams(dp(context, 18), dp(context, 18));
        markParams.rightMargin = dp(context, 10);
        markParams.topMargin = dp(context, 1);
        card.addView(mark, markParams);
        card.addView(text(context, value, 13, TEXT2), new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        return card;
    }

    /** A grey label over a group ("Where to look?"). */
    static TextView label(Context context, String value) {
        final TextView view = bold(context, value, 13, MUTED);
        view.setPadding(0, 0, 0, dp(context, 2));
        return view;
    }

    // --- buttons ------------------------------------------------------------------------------

    /** The crimson button with a gold edge: the one thing to do on a page. */
    static TextView primary(Context context, String label, View.OnClickListener onClick) {
        final TextView button = bold(context, label, 15, WASHI);
        button.setGravity(Gravity.CENTER);
        button.setLetterSpacing(0.06f);
        button.setPadding(dp(context, 12), 0, dp(context, 12), 0);
        button.setMinHeight(dp(context, 52));
        button.setBackground(touch(context, CRIMSON, GOLD));
        return focusable(button, onClick);
    }

    /** A plain button: an edge, no fill. */
    static TextView outline(Context context, String label, int textColor, int edge, View.OnClickListener onClick) {
        final TextView button = text(context, label, 14, textColor);
        button.setTypeface(bold(context));
        button.setGravity(Gravity.CENTER);
        button.setPadding(dp(context, 12), 0, dp(context, 12), 0);
        button.setMinHeight(dp(context, TOUCH));
        button.setBackground(touch(context, Color.TRANSPARENT, edge));
        return focusable(button, onClick);
    }

    /** A small button inside a card or row: it looks 36 dp tall and touches 48. */
    static TextView small(Context context, String label, int textColor, int edge, View.OnClickListener onClick) {
        final TextView button = text(context, label, 12, textColor);
        button.setTypeface(bold(context));
        button.setGravity(Gravity.CENTER);
        button.setSingleLine(true);
        button.setPadding(dp(context, 12), 0, dp(context, 12), 0);
        button.setMinHeight(dp(context, TOUCH));
        button.setMinWidth(dp(context, 56));
        button.setBackground(touchInset(context, Color.TRANSPARENT, edge, 6));
        return focusable(button, onClick);
    }

    /** A link: gold-grey words, 48 dp to touch. */
    static TextView link(Context context, String label, View.OnClickListener onClick) {
        final TextView link = text(context, label, 13, TEXT2);
        link.setPaintFlags(link.getPaintFlags() | Paint.UNDERLINE_TEXT_FLAG);
        link.setGravity(Gravity.CENTER);
        link.setPadding(dp(context, 8), 0, dp(context, 8), 0);
        link.setMinHeight(dp(context, TOUCH));
        link.setBackground(touch(context, Color.TRANSPARENT, 0));
        return focusable(link, onClick);
    }

    /**
     * A choice among several (a segmented row): crimson with a gold edge when chosen. It looks 40 dp tall
     * and touches 48.
     */
    static TextView segment(Context context, String label, boolean chosen, boolean enabled, View.OnClickListener onClick) {
        final TextView chip = text(context, label, 13, chosen ? WASHI : TEXT2);
        if (chosen) chip.setTypeface(bold(context));
        chip.setGravity(Gravity.CENTER);
        chip.setSingleLine(true);
        chip.setEllipsize(android.text.TextUtils.TruncateAt.END);
        chip.setMinHeight(dp(context, TOUCH));
        chip.setMinWidth(dp(context, 56));
        chip.setBackground(touchInset(context, chosen ? CRIMSON : PANEL, chosen ? GOLD : BORDER, 4));
        // After the background: its inset reports a top and bottom padding, and a background with padding
        // replaces the view's own, so set before it the sides came out 0 and a long name ("Performance")
        // touched both edges of its box.
        chip.setPadding(dp(context, 14), 0, dp(context, 14), 0);
        if (!enabled) return chip;  // the row it sits in is dimmed
        return focusable(chip, onClick);
    }

    /** A tag beside a name: "RESTART" (gold edge), "RECOMMENDED" (crimson fill) or a status. */
    static TextView badge(Context context, String label, int textColor, int fill, int edge) {
        final TextView tag = bold(context, label, 10, textColor);
        tag.setGravity(Gravity.CENTER);
        tag.setSingleLine(true);
        tag.setLetterSpacing(0.04f);
        tag.setPadding(dp(context, 6), dp(context, 2), dp(context, 6), dp(context, 2));
        tag.setBackground(box(context, fill, edge));
        return tag;
    }

    /** A crimson square with one kanji in it (推, 警). */
    static TextView seal(Context context, String kanji, int sizeDp, float sp, int color) {
        final TextView seal = kanji(context, kanji, sp, color, false);
        seal.setGravity(Gravity.CENTER);
        seal.setBackgroundColor(CRIMSON);
        seal.setLayoutParams(new LinearLayout.LayoutParams(dp(context, sizeDp), dp(context, sizeDp)));
        return seal;
    }

    // --- page pieces --------------------------------------------------------------------------

    /** A screen's top bar: back (48 dp), the title, its kanji in gold on the right. */
    static LinearLayout header(Context context, String title, String kanji, View.OnClickListener back) {
        final LinearLayout bar = new LinearLayout(context);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        final LinearLayout backButton = new LinearLayout(context);
        backButton.setGravity(Gravity.CENTER);
        backButton.setBackground(touch(context, Color.TRANSPARENT, BORDER));
        backButton.addView(new Glyph(context, Glyph.BACK, WASHI, 2f), new LinearLayout.LayoutParams(dp(context, 20), dp(context, 20)));
        backButton.setContentDescription(Tr.t("Back"));
        focusable(backButton, back);
        bar.addView(backButton, new LinearLayout.LayoutParams(dp(context, TOUCH), dp(context, TOUCH)));
        final TextView name = heading(context, title, 22);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.END);
        final LinearLayout.LayoutParams nameParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        nameParams.leftMargin = dp(context, 10);
        bar.addView(name, nameParams);
        if (kanji != null) {
            final TextView mark = kanji(context, kanji, 14, GOLD, false);
            mark.setLetterSpacing(0.2f);
            bar.addView(mark);
        }
        return bar;
    }

    // --- the redesign's shared pieces (docs-ui/DESIGN.md) ----------------------------------------

    /** A screen at least 600 dp wide (a tablet, or landscape): settings show two panes there. */
    static boolean wide(Context context) {
        final android.util.DisplayMetrics m = context.getResources().getDisplayMetrics();
        return m.widthPixels / m.density >= 600;
    }

    /**
     * The first sentence of a help text: what a row shows on its one line (the "?" opens the rest).
     * A sentence ends at ". ", "! ", "? " or a line break; "1.0" and "e.g." style dots without a space stay.
     */
    static String firstSentence(String text) {
        if (text == null) return null;
        final String t = text.trim();
        for (int i = 0; i < t.length(); ++i) {
            final char c = t.charAt(i);
            if (c == '\n') return t.substring(0, i).trim();
            if ((c == '.' || c == '!' || c == '?' || c == '。') && i + 1 < t.length()
                    && Character.isWhitespace(t.charAt(i + 1)) && i > 0) {
                return t.substring(0, i + 1).trim();
            }
        }
        return t;
    }

    /**
     * A row of a list that opens something (a settings category, a page): its kanji in a square (or a line
     * icon when `glyph` is set), the name, one line under it, and a chevron. `chosen`: the open category
     * of a two-pane list (crimson square, lighter panel). At least 56 dp tall (`compact`: 48).
     */
    static LinearLayout navRow(Context context, String kanji, String glyph, String title, String about,
                               boolean chosen, boolean chevron, boolean compact, View.OnClickListener onClick) {
        final LinearLayout row = new LinearLayout(context);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(context, compact ? 8 : 10), dp(context, 6), dp(context, 10), dp(context, 6));
        row.setMinimumHeight(dp(context, compact ? TOUCH : 56));
        row.setBackground(touch(context, chosen ? PANEL_HI : Color.TRANSPARENT, chosen ? GOLD_DIM : 0));
        final int square = compact ? 32 : 40;
        if (glyph != null) {
            final android.widget.FrameLayout box = new android.widget.FrameLayout(context);
            box.setBackground(box(context, chosen ? CRIMSON : PANEL_HI, chosen ? GOLD : BORDER));
            box.addView(new Glyph(context, glyph, chosen ? GOLD_LIGHT : GOLD, 1.75f),
                    new android.widget.FrameLayout.LayoutParams(dp(context, compact ? 16 : 20),
                            dp(context, compact ? 16 : 20), Gravity.CENTER));
            row.addView(box, new LinearLayout.LayoutParams(dp(context, square), dp(context, square)));
        } else {
            final TextView mark = kanji(context, kanji == null ? "" : kanji, kanji != null && kanji.length() > 1
                    ? (compact ? 11 : 13) : (compact ? 14 : 17), chosen ? GOLD_LIGHT : GOLD, false);
            mark.setGravity(Gravity.CENTER);
            mark.setLetterSpacing(0f);
            mark.setBackground(box(context, chosen ? CRIMSON : PANEL_HI, chosen ? GOLD : BORDER));
            row.addView(mark, new LinearLayout.LayoutParams(dp(context, square), dp(context, square)));
        }
        final LinearLayout words = new LinearLayout(context);
        words.setOrientation(LinearLayout.VERTICAL);
        final TextView name = bold(context, title, compact ? 14 : 15, WASHI);
        name.setSingleLine(true);
        name.setEllipsize(android.text.TextUtils.TruncateAt.END);
        words.addView(name);
        if (about != null && !about.isEmpty()) {
            final TextView line = text(context, about, 12, MUTED);
            line.setSingleLine(true);
            line.setEllipsize(android.text.TextUtils.TruncateAt.END);
            line.setPadding(0, dp(context, 1), 0, 0);
            words.addView(line);
        }
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(context, compact ? 10 : 14);
        row.addView(words, wordsParams);
        if (chevron) {
            final LinearLayout.LayoutParams arrowParams = new LinearLayout.LayoutParams(dp(context, 16), dp(context, 16));
            arrowParams.leftMargin = dp(context, 8);
            row.addView(new Glyph(context, Glyph.FORWARD, chosen ? GOLD_LIGHT : MUTED, 2f), arrowParams);
        }
        row.setContentDescription(about == null ? title : title + ". " + about);
        return focusable(row, onClick);
    }

    /**
     * A tile of a grid (the start screen's pages, the pause screen's actions): a line icon on the left, the
     * name and an optional line under it. At least 56 dp tall.
     */
    static LinearLayout tile(Context context, String glyph, int glyphColor, String title, String about,
                             View.OnClickListener onClick) {
        final LinearLayout tile = new LinearLayout(context);
        tile.setGravity(Gravity.CENTER_VERTICAL);
        tile.setPadding(dp(context, 14), dp(context, 8), dp(context, 12), dp(context, 8));
        tile.setMinimumHeight(dp(context, 56));
        tile.setBackground(touch(context, PANEL, BORDER));
        tile.addView(new Glyph(context, glyph, glyphColor, 1.75f), new LinearLayout.LayoutParams(dp(context, 22), dp(context, 22)));
        final LinearLayout words = new LinearLayout(context);
        words.setOrientation(LinearLayout.VERTICAL);
        final TextView name = bold(context, title, 14, WASHI);
        name.setMaxLines(2);
        name.setEllipsize(android.text.TextUtils.TruncateAt.END);
        words.addView(name);
        if (about != null && !about.isEmpty()) {
            final TextView line = text(context, about, 12, MUTED);
            line.setSingleLine(true);
            line.setEllipsize(android.text.TextUtils.TruncateAt.END);
            words.addView(line);
        }
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(context, 12);
        tile.addView(words, wordsParams);
        tile.setContentDescription(about == null ? title : title + ". " + about);
        return focusable(tile, onClick);
    }

    /** Views side by side in equal shares with a gap: a row of a tile grid. */
    static LinearLayout equalRow(Context context, int gapDp, View... views) {
        final LinearLayout row = new LinearLayout(context);
        for (View view : views) {
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
            if (row.getChildCount() > 0) params.leftMargin = dp(context, gapDp);
            row.addView(view, params);
        }
        return row;
    }

    static final int NOTICE_INFO = 0, NOTICE_WARNING = 1;

    /**
     * An inline notice (instead of a toast over the screen): an accent bar, an icon, a title, a line or
     * two, an optional button and a close ×. `dismiss` runs on ×; null leaves the × out.
     */
    static LinearLayout notice(Context context, int kind, String title, String detail, String actionLabel,
                               Runnable action, Runnable dismiss) {
        final int accent = kind == NOTICE_WARNING ? ERROR : GOLD;
        final LinearLayout card = new LinearLayout(context);
        card.setGravity(Gravity.CENTER_VERTICAL);
        final LayerDrawable bg = new LayerDrawable(new Drawable[] {box(context, PANEL_LOW, kind == NOTICE_WARNING
                ? ERROR_EDGE : BORDER), box(context, accent, 0)});
        bg.setLayerGravity(1, Gravity.START | Gravity.FILL_VERTICAL);
        bg.setLayerWidth(1, dp(context, 3));
        card.setBackground(bg);
        card.setPadding(dp(context, 14), dp(context, 8), dp(context, 4), dp(context, 8));
        final Glyph mark = new Glyph(context, kind == NOTICE_WARNING ? Glyph.ALERT : Glyph.INFO, accent, 1.75f);
        card.addView(mark, new LinearLayout.LayoutParams(dp(context, 20), dp(context, 20)));
        final LinearLayout words = new LinearLayout(context);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(bold(context, title, 14, WASHI));
        if (detail != null && !detail.isEmpty()) {
            final TextView line = text(context, detail, 12, TEXT2);
            line.setMaxLines(3);
            line.setEllipsize(android.text.TextUtils.TruncateAt.END);
            words.addView(line);
        }
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(context, 12);
        card.addView(words, wordsParams);
        if (actionLabel != null && action != null) {
            final TextView button = small(context, actionLabel, GOLD_LIGHT, GOLD, v -> action.run());
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            params.leftMargin = dp(context, 8);
            card.addView(button, params);
        }
        if (dismiss != null) {
            final android.widget.FrameLayout close = new android.widget.FrameLayout(context);
            close.setBackground(touch(context, Color.TRANSPARENT, 0));
            close.addView(new Glyph(context, Glyph.CLOSE, MUTED, 2f),
                    new android.widget.FrameLayout.LayoutParams(dp(context, 16), dp(context, 16), Gravity.CENTER));
            close.setContentDescription(Tr.t("Close"));
            focusable(close, v -> dismiss.run());
            card.addView(close, new LinearLayout.LayoutParams(dp(context, 44), dp(context, TOUCH)));
        }
        return card;
    }

    /**
     * The "?" beside a setting's name: opens or shuts its whole description. 48 dp to touch, out of a
     * gamepad's way (a gamepad on the row opens the description by itself).
     */
    static TextView helpMark(Context context, boolean open, View.OnClickListener onClick) {
        final TextView mark = bold(context, "", 12, GOLD);
        mark.setGravity(Gravity.CENTER);
        setHelpMark(mark, open);
        mark.setOnClickListener(onClick);
        mark.setFocusable(false);
        return mark;
    }

    /** The "?" (closed) or "−" (open, filled gold) of helpMark. Drawn 20 dp in the middle of its 40 x 44 touch. */
    static void setHelpMark(TextView mark, boolean open) {
        final Context context = mark.getContext();
        mark.setText(open ? "−" : "?");
        mark.setTextColor(open ? INK : GOLD);
        final GradientDrawable ring = new GradientDrawable();
        ring.setShape(GradientDrawable.OVAL);
        ring.setColor(open ? GOLD : Color.TRANSPARENT);
        ring.setStroke(Math.max(1, dp(context, 1.25f)), open ? GOLD : GOLD_DIM);
        final int padX = dp(context, 10), padY = dp(context, 12);
        mark.setBackground(new InsetDrawable(ring, padX, padY, padX, padY));
        mark.setPadding(0, 0, 0, 0);
        mark.setMinWidth(dp(context, 40));
        mark.setMinHeight(dp(context, 44));
        mark.setContentDescription(Tr.t(open ? "Hide details" : "Show details"));
    }

    /** "Step 2 of 4" with the step's kanji, and the four bars under it. */
    static LinearLayout steps(Context context, int step, int count, String kanji) {
        final LinearLayout box = new LinearLayout(context);
        box.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout line = new LinearLayout(context);
        line.setGravity(Gravity.CENTER_VERTICAL);
        line.addView(text(context, String.format(java.util.Locale.ROOT, Tr.t("Step %d of %d"), step, count), 12, MUTED),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final TextView mark = kanji(context, kanji, 12, GOLD, false);
        mark.setLetterSpacing(0.2f);
        line.addView(mark);
        box.addView(line);
        final LinearLayout bars = new LinearLayout(context);
        for (int i = 1; i <= count; ++i) {
            final View bar = new View(context);
            bar.setBackgroundColor(i <= step ? GOLD : BORDER);
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, dp(context, 4), 1f);
            if (i > 1) params.leftMargin = dp(context, 6);
            bars.addView(bar, params);
        }
        final LinearLayout.LayoutParams barsParams = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        barsParams.topMargin = dp(context, 8);
        box.addView(bars, barsParams);
        return box;
    }

    /** A gamepad button in a gold ring ("A", "B", "START", "L / R") and what it does. */
    static LinearLayout padHint(Context context, String button, String does) {
        final LinearLayout hint = new LinearLayout(context);
        hint.setGravity(Gravity.CENTER_VERTICAL);
        final TextView key = bold(context, button, button.length() == 1 ? 11 : 10, GOLD_LIGHT);
        key.setGravity(Gravity.CENTER);
        final GradientDrawable ring = new GradientDrawable();
        ring.setColor(Color.TRANSPARENT);
        ring.setStroke(Math.max(1, dp(context, 1.5f)), GOLD);
        ring.setCornerRadius(dp(context, 10));
        key.setBackground(ring);
        key.setPadding(dp(context, button.length() == 1 ? 0 : 6), 0, dp(context, button.length() == 1 ? 0 : 6), 0);
        final LinearLayout.LayoutParams keyParams = new LinearLayout.LayoutParams(
                button.length() == 1 ? dp(context, 20) : ViewGroup.LayoutParams.WRAP_CONTENT, dp(context, 20));
        keyParams.rightMargin = dp(context, 6);
        hint.addView(key, keyParams);
        hint.addView(text(context, does, 12, MUTED));
        return hint;
    }

    /** A gamepad (or a keyboard with D-pad keys) is connected: the button hints are worth showing. */
    static boolean controllerConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            final InputDevice device = InputDevice.getDevice(id);
            // A keyboard-mode pad (cheap Bluetooth pads, PS3 clones) counts too: the game reads it as one.
            if (PadLayout.isPad(device)) return true;
        }
        return false;
    }

    // --- keeping a gamepad's place when a page is drawn again -----------------------------------

    /**
     * Where the focus sits under `root`, as the child index at each level, or null when nothing there
     * has it (touch mode). The launcher draws a page or a settings category again after each change;
     * the new views have the same shape, so the same path finds the control the player was on.
     */
    static int[] focusPath(ViewGroup root) {
        final List<Integer> path = new ArrayList<>();
        View at = root;
        while (at instanceof ViewGroup && ((ViewGroup) at).getFocusedChild() != null) {
            final View child = ((ViewGroup) at).getFocusedChild();
            path.add(((ViewGroup) at).indexOfChild(child));
            at = child;
        }
        if (path.isEmpty() || !at.isFocused()) return null;
        final int[] out = new int[path.size()];
        for (int i = 0; i < out.length; ++i) out[i] = path.get(i);
        return out;
    }

    /** Puts the focus back where focusPath found it (or as close as the new views allow). */
    static void restoreFocus(ViewGroup root, int[] path) {
        if (path == null) return;
        View at = root;
        for (int index : path) {
            if (!(at instanceof ViewGroup) || index >= ((ViewGroup) at).getChildCount()) break;
            at = ((ViewGroup) at).getChildAt(index);
        }
        // A control the change turned off (a save state slot's Delete once it is empty): the nearest one
        // around it that can take the focus (the first under `root` at worst), so a gamepad keeps its ring.
        for (View near = at; near != null;
             near = near != root && near.getParent() instanceof View ? (View) near.getParent() : null) {
            if (near.requestFocus()) return;
        }
    }

    // --- small views --------------------------------------------------------------------------

    /**
     * A line icon from the mockups' 24 x 24 outline set, drawn from a tiny subset of SVG path data
     * (M L H V Z, upper case absolute, lower case relative) plus "O cx cy r" for a circle, "R x y w h r"
     * for a rounded box and "A cx cy r start sweep" for an arc (degrees, clockwise from three o'clock as
     * Android's Path counts them; SVG's own arc needs its endpoints solved), so the launcher needs no
     * drawable resources.
     */
    static final class Glyph extends View {
        static final String CHECK = "M5 12l5 5 9-10";
        static final String SLIDERS = "M4 6h10M18 6h2M4 12h4M12 12h8M4 18h12 O16 6 2 O10 12 2 O18 18 2";
        static final String SAVE = "M5 3h11l3 3v15H5z M8 3v5h7V3 M8 21v-7h8v7";
        static final String IMAGE = "R3 4 18 16 2 O9 10 2 M21 17l-5-5-9 8";
        static final String LOG = "M6 3h8l4 4v14H6z M14 3v4h4M9 12h6M9 16h6";
        static final String DISC = "O12 12 9 O12 12 2.5";
        static final String PHONE = "R7 2 10 20 2 M11 18h2";
        static final String INFO = "O12 12 9 M12 11v6M12 7.5v.5";
        static final String BACK = "M15 6l-6 6 6 6";
        static final String CHIP = "R6 6 12 12 1 M9 2v4M15 2v4M9 18v4M15 18v4M2 9h4M2 15h4M18 9h4M18 15h4";
        static final String FAILED = "O12 12 9 M9 9l6 6M15 9l-6 6";
        static final String PLUS = "M12 5v14M5 12h14";
        static final String ALERT = "O12 12 9 M12 7v6M12 16.5v.5";
        static final String FOLDER = "M3 6h6l2 2h10v11H3z";
        static final String DOTS = "O6 12 .6 O12 12 .6 O18 12 .6";
        /** 文 and A: the translation patch. */
        static final String LANGUAGE = "M3 6h10M8 3.5v2.5M5 6l7 9M11 6l-7 9M13 21l4-9 4 9M14.5 17.5h5";
        static final String FORWARD = "M9 6l6 6-6 6";
        // The in-game menu's actions (Pause.dc.html): Resume (drawn filled), the touch layout, Restart,
        // Quit, and leaving a LAN game.
        static final String PLAY = "M7 4l13 8-13 8z";
        static final String MOVE = "M12 3v18M3 12h18M12 3l-3 3M12 3l3 3M12 21l-3-3M12 21l3-3M3 12l3-3M3 12l3 3"
                + "M21 12l-3-3M21 12l-3 3";
        static final String RESTART = "A12 11 8 0 -315 M20 4v7h-7";
        static final String POWER = "M12 3v9 A12 12 8 225 -270";
        static final String EXIT = "M14 4h5v16h-5M10 8l-4 4 4 4M6 12h11";
        /** The in-app recorder (GameRecorder): a ring round a dot to Record, a square to stop. */
        static final String RECORD = "O12 12 9 O12 12 3.5";
        static final String STOP = "O12 12 9 R9 9 6 6 1";
        /** The notices' close ×. */
        static final String CLOSE = "M6 6l12 12M18 6L6 18";

        private final Path path = new Path();
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final float width;
        private final android.graphics.Matrix scale = new android.graphics.Matrix();
        private final Path drawn = new Path();

        Glyph(Context context, String spec, int color, float strokeWidth) {
            super(context);
            width = strokeWidth;
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setColor(color);
            parse(spec, path);
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }

        void setColor(int color) {
            paint.setColor(color);
            invalidate();
        }

        /** Filled as well as outlined: the mockups' solid shapes (Resume's triangle). */
        Glyph filled() {
            paint.setStyle(Paint.Style.FILL_AND_STROKE);
            invalidate();
            return this;
        }

        void setSpec(String spec) {
            path.reset();
            parse(spec, path);
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float s = Math.min(getWidth(), getHeight()) / 24f;
            scale.setScale(s, s);
            path.transform(scale, drawn);
            paint.setStrokeWidth(width * s);
            canvas.drawPath(drawn, paint);
        }

        private static final Pattern TOKEN = Pattern.compile("[MmLlHhVvZzORA]|-?(?:\\d+\\.?\\d*|\\.\\d+)");

        private static void parse(String spec, Path out) {
            final List<String> tokens = new ArrayList<>();
            final Matcher m = TOKEN.matcher(spec);
            while (m.find()) tokens.add(m.group());
            float x = 0, y = 0, startX = 0, startY = 0;
            char command = 'M';
            int i = 0;
            while (i < tokens.size()) {
                final String t = tokens.get(i);
                if (Character.isLetter(t.charAt(0))) {
                    command = t.charAt(0);
                    ++i;
                    if (command == 'Z' || command == 'z') {
                        out.close();
                        x = startX;
                        y = startY;
                        continue;
                    }
                }
                switch (command) {
                    case 'M': case 'm': {
                        final float nx = num(tokens, i++), ny = num(tokens, i++);
                        x = command == 'm' ? x + nx : nx;
                        y = command == 'm' ? y + ny : ny;
                        out.moveTo(x, y);
                        startX = x;
                        startY = y;
                        command = command == 'm' ? 'l' : 'L';  // further pairs are lines
                        break;
                    }
                    case 'L': case 'l': {
                        final float nx = num(tokens, i++), ny = num(tokens, i++);
                        x = command == 'l' ? x + nx : nx;
                        y = command == 'l' ? y + ny : ny;
                        out.lineTo(x, y);
                        break;
                    }
                    case 'H': case 'h':
                        x = command == 'h' ? x + num(tokens, i++) : num(tokens, i++);
                        out.lineTo(x, y);
                        break;
                    case 'V': case 'v':
                        y = command == 'v' ? y + num(tokens, i++) : num(tokens, i++);
                        out.lineTo(x, y);
                        break;
                    case 'O':
                        out.addCircle(num(tokens, i), num(tokens, i + 1), num(tokens, i + 2), Path.Direction.CW);
                        i += 3;
                        break;
                    case 'R': {
                        final float bx = num(tokens, i), by = num(tokens, i + 1);
                        final float r = num(tokens, i + 4);
                        out.addRoundRect(new RectF(bx, by, bx + num(tokens, i + 2), by + num(tokens, i + 3)), r, r,
                                Path.Direction.CW);
                        i += 5;
                        break;
                    }
                    case 'A': {
                        final float cx = num(tokens, i), cy = num(tokens, i + 1), r = num(tokens, i + 2);
                        final float start = num(tokens, i + 3), sweep = num(tokens, i + 4);
                        // A contour of its own: no line joins it to the point before.
                        out.arcTo(new RectF(cx - r, cy - r, cx + r, cy + r), start, sweep, true);
                        final double end = Math.toRadians(start + sweep);
                        x = cx + r * (float) Math.cos(end);
                        y = cy + r * (float) Math.sin(end);
                        i += 5;
                        break;
                    }
                    default:
                        ++i;
                        break;
                }
            }
        }

        private static float num(List<String> tokens, int i) {
            try {
                return i < tokens.size() ? Float.parseFloat(tokens.get(i)) : 0f;
            } catch (NumberFormatException e) {
                return 0f;
            }
        }
    }

    /** The on/off switch of a setting row (the row itself is what takes the tap). */
    static final class Switch extends View {
        private final boolean on;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF rect = new RectF();

        Switch(Context context, boolean on) {
            super(context);
            this.on = on;
            setLayoutParams(new LinearLayout.LayoutParams(dp(context, 46), dp(context, 26)));
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float w = getWidth(), h = getHeight(), edge = Math.max(1, dp(getContext(), 1));
            rect.set(edge / 2, edge / 2, w - edge / 2, h - edge / 2);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(on ? CRIMSON : RULE);
            canvas.drawRoundRect(rect, h / 2, h / 2, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(edge);
            paint.setColor(on ? GOLD : RING_OFF);
            canvas.drawRoundRect(rect, h / 2, h / 2, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(on ? GOLD_LIGHT : MUTED);
            final float knob = h / 2 - dp(getContext(), 4);
            canvas.drawCircle(on ? w - h / 2 : h / 2, h / 2, knob, paint);
        }
    }

    /** A radio mark: a gold ring with a dot when chosen. */
    static final class Radio extends View {
        private final boolean on;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        Radio(Context context, boolean on) {
            super(context);
            this.on = on;
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float size = Math.min(getWidth(), getHeight()), ring = dp(getContext(), 2);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(ring);
            paint.setColor(on ? GOLD : RING_OFF);
            canvas.drawCircle(getWidth() / 2f, getHeight() / 2f, size / 2 - ring / 2, paint);
            if (!on) return;
            paint.setStyle(Paint.Style.FILL);
            canvas.drawCircle(getWidth() / 2f, getHeight() / 2f, size / 4, paint);
        }
    }

    /** A tick box (texture mods): a gold edge, a tick when on. */
    static TextView tick(Context context, boolean on) {
        final TextView box = bold(context, on ? "✓" : "", 14, INK);
        box.setGravity(Gravity.CENTER);
        box.setBackground(box(context, on ? GOLD : Color.TRANSPARENT, on ? GOLD : RING_OFF));
        box.setLayoutParams(new LinearLayout.LayoutParams(dp(context, 22), dp(context, 22)));
        box.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        return box;
    }

    /**
     * A value among steps (Render Resolution, opacity): − and + either side of a gold track whose knob
     * can be dragged. With a gamepad, left and right move it while it is focused. `released` runs (posted,
     * like a click) when a drag ends or a step is taken.
     */
    static final class Track extends View {
        interface Listener {
            void moving(int step);
            void released(int step);
        }

        private final int steps;
        private int step;
        private Listener listener;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        Track(Context context, int steps, int step) {
            super(context);
            this.steps = Math.max(steps, 1);
            this.step = Math.max(0, Math.min(step, this.steps));
            focusable(this, null);
            setForeground(null);  // the knob shows the focus instead (a ring round the whole row is too much)
        }

        void setListener(Listener listener) { this.listener = listener; }

        /** One step left (-1) or right (+1), as − and + do. */
        void nudge(int by) {
            final int to = Math.max(0, Math.min(steps, step + by));
            if (to == step) return;
            step = to;
            invalidate();
            if (listener != null) {
                listener.moving(to);
                final Listener l = listener;
                post(() -> l.released(to));
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            final float knob = dp(getContext(), 10), line = dp(getContext(), 4);
            final float left = knob, right = getWidth() - knob, mid = getHeight() / 2f;
            final float x = left + (right - left) * step / steps;
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(BORDER);
            canvas.drawRect(left, mid - line / 2, right, mid + line / 2, paint);
            paint.setColor(isEnabled() ? GOLD : RING_OFF);
            canvas.drawRect(left, mid - line / 2, x, mid + line / 2, paint);
            if (isFocused()) {
                paint.setColor(GOLD_LIGHT);
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(dp(getContext(), 2));
                canvas.drawCircle(x, mid, knob + dp(getContext(), 4), paint);
                paint.setStyle(Paint.Style.FILL);
            }
            paint.setColor(INK);
            canvas.drawCircle(x, mid, knob, paint);
            paint.setColor(isEnabled() ? GOLD_LIGHT : MUTED);
            canvas.drawCircle(x, mid, knob - dp(getContext(), 3), paint);
        }

        @Override
        protected void onFocusChanged(boolean gained, int direction, android.graphics.Rect previous) {
            super.onFocusChanged(gained, direction, previous);
            invalidate();
        }

        @Override
        public boolean onKeyDown(int keyCode, KeyEvent event) {
            if (isEnabled() && (keyCode == KeyEvent.KEYCODE_DPAD_LEFT || keyCode == KeyEvent.KEYCODE_DPAD_RIGHT)) {
                final int by = keyCode == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : 1;
                // At an end, let the key move the focus on (to − or +) instead of doing nothing.
                if ((by < 0 && step == 0) || (by > 0 && step == steps)) return super.onKeyDown(keyCode, event);
                nudge(by);
                return true;
            }
            return super.onKeyDown(keyCode, event);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (!isEnabled()) return false;
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    getParent().requestDisallowInterceptTouchEvent(true);
                    // fall through: the press moves the knob as a drag does
                case MotionEvent.ACTION_MOVE: {
                    final float knob = dp(getContext(), 10);
                    final float span = Math.max(getWidth() - 2 * knob, 1);
                    final int at = Math.max(0, Math.min(steps, Math.round((e.getX() - knob) / span * steps)));
                    if (at != step) {
                        step = at;
                        if (listener != null) listener.moving(at);
                        invalidate();
                    }
                    return true;
                }
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    // Posted like a click: the listener may rebuild the rows (removeAllViews), and doing
                    // that inside this touch dispatch crashed the next draw (NullPointerException in
                    // ViewGroup.dispatchDraw, tester video 2026-11-07, reproduced on a Redmi).
                    if (listener != null) {
                        final Listener l = listener;
                        final int picked = step;
                        post(() -> l.released(picked));
                    }
                    return true;
                default:
                    return true;
            }
        }
    }

    /** − track +, the way the mockup's volume rows are drawn; 48 dp tall. */
    static LinearLayout stepper(Context context, Track track, boolean enabled) {
        final LinearLayout row = new LinearLayout(context);
        row.setGravity(Gravity.CENTER_VERTICAL);
        for (int side = -1; side <= 1; side += 2) {
            final int by = side;
            final TextView button = bold(context, side < 0 ? "−" : "+", 18, TEXT2);
            button.setGravity(Gravity.CENTER);
            button.setBackground(touchInset(context, PANEL, BORDER, 6));
            button.setContentDescription(side < 0 ? Tr.t("Less") : Tr.t("More"));
            if (enabled) focusable(button, v -> track.nudge(by));  // else the row is dimmed
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(dp(context, TOUCH), dp(context, TOUCH));
            if (side < 0) {
                row.addView(button, params);
                final LinearLayout.LayoutParams trackParams = new LinearLayout.LayoutParams(0, dp(context, TOUCH), 1f);
                trackParams.leftMargin = dp(context, 6);
                trackParams.rightMargin = dp(context, 6);
                row.addView(track, trackParams);
            } else {
                row.addView(button, params);
            }
        }
        track.setEnabled(enabled);
        if (!enabled) track.setFocusable(false);
        return row;
    }

    /** Layered: a one dp gold line on top of the panel colour (the bottom sheets' top edge). */
    static Drawable topEdge(Context context, int fill, int edge) {
        final LayerDrawable layers = new LayerDrawable(new Drawable[] {box(context, edge, 0), box(context, fill, 0)});
        layers.setLayerInset(1, 0, Math.max(1, dp(context, 1)), 0, 0);
        return layers;
    }
}
