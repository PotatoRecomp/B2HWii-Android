package com.shiinobu.basara;

import android.app.Dialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;
import java.util.Locale;

/**
 * The GPU Driver page (GpuDriver in the mockups) and the sheet shown when the last start failed on a
 * custom driver (DriverFailed). Built on GpuDrivers: the installed drivers, what the game's probe found
 * on each start (caps.txt: the Vulkan version, how each renderer ran), why the last one failed
 * (failed.txt), and the phone's own driver (its Vulkan version from Android's feature list, and whether
 * the game ran 20 s on it). Each driver shows WORKS (COCOK), NOT TRIED (BELUM DICOBA) or NOT SUPPORTED
 * (TIDAK DIDUKUNG).
 */
final class GpuDriverPage {
    private final LauncherActivity a;
    private final LinearLayout list;
    private final View view;

    GpuDriverPage(LauncherActivity activity, Runnable back) {
        a = activity;
        final LinearLayout page = new LinearLayout(a);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(20), dp(16), dp(20), dp(16));
        page.addView(Look.header(a, Tr.t("GPU Driver"), "駆動", v -> back.run()));

        final LinearLayout gpu = Look.card(a, false);
        gpu.setGravity(Gravity.TOP);
        final Look.Glyph chip = new Look.Glyph(a, Look.Glyph.CHIP, Look.GOLD, 1.75f);
        final LinearLayout.LayoutParams chipParams = new LinearLayout.LayoutParams(dp(24), dp(24));
        chipParams.topMargin = dp(2);
        gpu.addView(chip, chipParams);
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        final String name = a.settings.gpuName();
        words.addView(Look.bold(a, name.isEmpty() ? Tr.t("This phone's GPU") : name, 15, Look.WASHI));
        words.addView(Look.text(a, Tr.t("The game needs Vulkan 1.1 or newer, with a few extra features."), 12, Look.MUTED));
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        gpu.addView(words, wordsParams);
        page.addView(gpu, Ui.matchWidth(dp(12)));

        page.addView(Look.label(a, Tr.t("Installed drivers")), Ui.matchWidth(dp(16)));
        list = new LinearLayout(a);
        list.setOrientation(LinearLayout.VERTICAL);
        page.addView(list, Ui.matchWidth(dp(6)));

        final LinearLayout install = new LinearLayout(a);
        install.setGravity(Gravity.CENTER);
        install.setBackground(Look.touch(a, Color.TRANSPARENT, Look.GOLD));
        install.addView(new Look.Glyph(a, Look.Glyph.PLUS, Look.GOLD_LIGHT, 2f), new LinearLayout.LayoutParams(dp(18), dp(18)));
        final TextView installLabel = Look.bold(a, Tr.t("Install a driver from a .zip file"), 14, Look.GOLD_LIGHT);
        installLabel.setPadding(dp(8), 0, 0, 0);
        install.addView(installLabel);
        Look.focusable(install, v -> install());
        if (!GpuDrivers.supported()) {
            install.setAlpha(0.4f);
            install.setEnabled(false);
        }
        final LinearLayout.LayoutParams installParams = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                dp(Look.TOUCH));
        installParams.topMargin = dp(12);
        page.addView(install, installParams);

        page.addView(Look.hint(a, Tr.t("A driver's Vulkan version is checked the first time the game starts with it. "
                + "If a driver fails, the app goes back to the system driver and says why.")), Ui.matchWidth(dp(16)));

        page.addView(new View(a), new LinearLayout.LayoutParams(1, 0, 1f));
        final LinearLayout restart = new LinearLayout(a);
        restart.setGravity(Gravity.CENTER_VERTICAL);
        restart.addView(Look.badge(a, Tr.t("Restart").toUpperCase(Locale.ROOT), Look.GOLD_LIGHT, Color.TRANSPARENT, Look.GOLD));
        final TextView restartText = Look.text(a, Tr.t("Changing the driver takes effect when the game starts again."), 12,
                Look.MUTED);
        restartText.setPadding(dp(8), 0, 0, 0);
        restart.addView(restartText, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        page.addView(restart, Ui.matchWidth(dp(20)));

        final ScrollView scroll = new ScrollView(a);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(page);
        view = scroll;
        refresh();
    }

    View view() {
        return view;
    }

    /** The drivers again: the system one first, then each installed one, the chosen one lit. */
    void refresh() {
        final int[] focus = Look.focusPath(list);
        refill();
        Look.restoreFocus(list, focus);
    }

    private void refill() {
        list.removeAllViews();
        final String chosen = a.settings.gpuDriver();
        final GpuDrivers.Check system = GpuDrivers.checkSystem(a);
        final String vendor = vendor(a.settings.gpuName());
        final StringBuilder systemLine = new StringBuilder(vendor.isEmpty() ? Tr.t("The phone's own")
                : vendor + Tr.t(", the phone's own"));
        if (system.vulkan != null) systemLine.append(" · Vulkan ").append(system.vulkan);
        if (system.state == GpuDrivers.FAILED) {
            systemLine.append(" · ").append(Tr.t("below Vulkan 1.1: the game may need the OpenGL ES renderer"));
        } else if (system.ranAt > 0) {
            systemLine.append(" · ").append(Tr.t("ran fine ")).append(when(system.ranAt));
        }
        list.addView(row(Tr.t("System driver"), system.state, systemLine.toString(), chosen.isEmpty(), null,
                () -> choose(null)));
        if (!GpuDrivers.supported()) return;
        for (GpuDrivers.Driver driver : GpuDrivers.installed(a)) {
            final GpuDrivers.Check check = GpuDrivers.check(driver);
            final StringBuilder line = new StringBuilder();
            if (check.state == GpuDrivers.FAILED) {
                line.append(why(check, a.settings.gpuName()));
            } else {
                if (check.driverText != null) line.append(check.driverText);
                if (check.vulkan != null) line.append(line.length() > 0 ? " · " : "").append("Vulkan ").append(check.vulkan);
                if (check.state == GpuDrivers.WORKS) {
                    line.append(line.length() > 0 ? " · " : "").append(Tr.t("ran fine ")).append(when(check.ranAt));
                } else {
                    line.append(line.length() > 0 ? " · " : "").append(Tr.t("its Vulkan version is checked at its first start"));
                }
                if (!driver.author.isEmpty()) line.append(" · ").append(Tr.t("By ")).append(driver.author);
            }
            final View row = row(driver.label(), check.state, line.toString(), driver.id.equals(chosen),
                    () -> remove(driver), () -> {
                        if (check.state == GpuDrivers.FAILED) confirmRetry(driver, check);
                        else choose(driver);
                    });
            list.addView(row, Ui.matchWidth(dp(8)));
        }
    }

    /** One driver: a radio mark (an X for one that failed), its name, its badge and what is known. */
    private View row(String name, int state, String line, boolean chosen, Runnable remove, Runnable pick) {
        final boolean failed = state == GpuDrivers.FAILED;
        final LinearLayout card = new LinearLayout(a);
        card.setPadding(dp(14), dp(12), dp(14), dp(12));
        card.setMinimumHeight(dp(Look.TOUCH));
        card.setBackground(Look.touch(a, failed && !chosen ? Look.PANEL_LOW : chosen ? Look.PANEL_HI : Look.PANEL,
                failed && !chosen ? Look.ERROR_EDGE : chosen ? Look.GOLD : Look.BORDER));
        final View mark = failed && !chosen ? new Look.Glyph(a, Look.Glyph.FAILED, Look.ERROR, 2.25f) : new Look.Radio(a, chosen);
        final LinearLayout.LayoutParams markParams = new LinearLayout.LayoutParams(dp(20), dp(20));
        markParams.topMargin = dp(1);
        card.addView(mark, markParams);
        final LinearLayout words = new LinearLayout(a);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(Look.bold(a, name, 15, failed && !chosen ? Look.TEXT2 : Look.WASHI));
        final android.text.SpannableStringBuilder status = new android.text.SpannableStringBuilder();
        final TextView badge;
        if (state == GpuDrivers.WORKS) badge = Look.badge(a, Tr.t("Works").toUpperCase(Locale.getDefault()), Look.OK, Color.TRANSPARENT, Look.OK);
        else if (failed) badge = Look.badge(a, Tr.t("Not supported").toUpperCase(Locale.getDefault()), Look.WASHI, Look.CRIMSON_DARK, 0);
        else badge = Look.badge(a, Tr.t("Not tried yet").toUpperCase(Locale.getDefault()), Look.TEXT2, Color.TRANSPARENT, Look.MUTED);
        final LinearLayout badgeLine = new LinearLayout(a);
        badgeLine.setGravity(Gravity.CENTER_VERTICAL);
        badgeLine.addView(badge);
        badgeLine.setPadding(0, dp(4), 0, 0);
        words.addView(badgeLine);
        status.append(line);
        final TextView text = Look.text(a, status, 12, chosen ? Look.TEXT2 : Look.MUTED);
        text.setPadding(0, dp(4), 0, 0);
        text.setMaxLines(4);
        text.setEllipsize(android.text.TextUtils.TruncateAt.END);
        words.addView(text);
        if (remove != null) {
            final TextView button = Look.small(a, Tr.t("Remove"), failed ? Look.ERROR : Look.TEXT2,
                    failed ? Look.ERROR_EDGE : Look.BORDER, v -> remove.run());
            final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            params.gravity = Gravity.END;
            words.addView(button, params);
        }
        final LinearLayout.LayoutParams wordsParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        wordsParams.leftMargin = dp(12);
        card.addView(words, wordsParams);
        card.setContentDescription(name + ". " + badge.getText() + ". " + line);
        return Look.focusable(card, v -> pick.run());
    }

    private void choose(GpuDrivers.Driver driver) {
        a.settings.setGpuDriver(driver == null ? "" : driver.id);
        save(a);
        refresh();
    }

    /** A driver that failed before: say why, and give it another go only when asked. */
    private void confirmRetry(GpuDrivers.Driver driver, GpuDrivers.Check check) {
        new Sheet(a, Tr.t("This driver failed last time"), why(check, a.settings.gpuName()))
                .action(Tr.t("Try It Again"), Tr.t("Chosen for the next start. If it fails again, the app goes back "
                        + "to the system driver by itself."), true, false, () -> {
                            GpuDrivers.forgetFailure(driver);
                            choose(driver);
                        })
                .action(Tr.t("Cancel"), null, false, false, null)
                .show();
    }

    private void remove(GpuDrivers.Driver driver) {
        if (driver.id.equals(a.settings.gpuDriver())) a.settings.setGpuDriver("");
        GpuDrivers.remove(a, driver);
        save(a);
        refresh();
    }

    /** Install from a .zip (the in-game menu's Install GPU Driver), then offer to use it. */
    private void install() {
        if (!AppFiles.hasFileAccess(a)) {
            new Sheet(a, Tr.t("Allow file access"), Tr.t("To list the folders on this phone."))
                    .step("1", Tr.t("Open Settings"), AppFiles.fileAccessStep())
                    .step("2", Tr.t("Come back"), Tr.t("Then tap the button again."))
                    .action(Tr.t("Open Settings"), null, true, false, a::openFileAccessSettings)
                    .action(Tr.t("Cancel"), null, false, false, null)
                    .show();
            return;
        }
        FileBrowser.showFiles(a, FileBrowser.downloads(), Tr.t("Choose a GPU driver"),
                Tr.t("A driver .zip with a meta.json inside (Turnip for Adreno)."),
                f -> f.getName().toLowerCase(Locale.ROOT).endsWith(".zip"),
                Tr.t("No folders or .zip files here."), file -> {
                    try {
                        final GpuDrivers.Driver driver = GpuDrivers.install(a, file);
                        refresh();
                        new Sheet(a, Tr.t("Installed ") + driver.label(), Tr.t("Use it from the next game start? Its "
                                + "Vulkan version is checked then; if it fails, the app goes back to the system driver."))
                                .action(Tr.t("Use It"), null, true, false, () -> choose(driver))
                                .action(Tr.t("Not Now"), null, false, false, null)
                                .show();
                    } catch (java.io.IOException e) {
                        new Sheet(a, Tr.t("Not a driver"), e.getMessage())
                                .action(Tr.t("OK"), null, true, false, null).show();
                    }
                });
    }

    private static void save(LauncherActivity a) {
        try {
            AppFiles.writeConfig(a, a.settings);
        } catch (Exception e) {
            android.util.Log.e("Basara", "could not save the settings", e);
        }
    }

    /** Why a driver cannot be used, in words: its Vulkan version, else what the game wrote, else what it misses. */
    static String why(GpuDrivers.Check check, String gpu) {
        if (check.vulkan != null && older(check.vulkan)) {
            return String.format(Locale.ROOT, Tr.t("Only Vulkan %s on this phone, so the game cannot start."), check.vulkan);
        }
        if (check.reason != null && !check.reason.isEmpty()) return check.reason;
        if (check.missing != null) return Tr.t("It lacks what the game needs: ") + check.missing + ".";
        return Tr.t("The game could not start with it.");
    }

    /** "1.0" and the like: below the Vulkan 1.1 the game needs. */
    private static boolean older(String version) {
        try {
            final String[] parts = version.split("\\.");
            final int major = Integer.parseInt(parts[0]), minor = parts.length > 1 ? Integer.parseInt(parts[1]) : 0;
            return major < 1 || (major == 1 && minor < 1);
        } catch (NumberFormatException e) {
            return false;
        }
    }

    /** The GPU's maker, from GL_RENDERER, for the system driver's line ("Qualcomm, the phone's own"). */
    private static String vendor(String gpu) {
        final String g = gpu == null ? "" : gpu.toLowerCase(Locale.ROOT);
        if (g.contains("adreno")) return "Qualcomm";
        if (g.contains("mali") || g.contains("immortalis")) return "Arm";
        if (g.contains("powervr")) return "Imagination";
        if (g.contains("xclipse")) return "Samsung";
        return "";
    }

    private static String when(long ms) {
        final java.util.Date date = new java.util.Date(ms);
        if (android.text.format.DateUtils.isToday(ms)) {
            return new java.text.SimpleDateFormat("HH:mm", Locale.getDefault()).format(date);
        }
        return new java.text.SimpleDateFormat("d MMM HH:mm", Locale.getDefault()).format(date);
    }

    // --- the failed start's sheet ----------------------------------------------------------------

    /**
     * The last start failed with a custom driver (GpuDrivers.checkDriverLastStart turned it off): which one
     * and why, then one tap to start with a driver that works (another installed one that ran, else the
     * phone's own), another driver, or the log for the developer.
     */
    static void showFailure(LauncherActivity a, GpuDrivers.Failure failure) {
        final String gpu = a.settings.gpuName();
        final GpuDrivers.Check check = failure.driver != null ? GpuDrivers.check(failure.driver) : null;
        GpuDrivers.Driver working = null;
        final List<GpuDrivers.Driver> drivers = GpuDrivers.installed(a);
        for (GpuDrivers.Driver d : drivers) {
            if (!d.id.equals(failure.id) && GpuDrivers.check(d).state == GpuDrivers.WORKS) {
                working = d;
                break;
            }
        }
        final GpuDrivers.Driver use = working;

        final Dialog dialog = new Dialog(a);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        final LinearLayout sheet = new LinearLayout(a);
        sheet.setOrientation(LinearLayout.VERTICAL);
        sheet.setPadding(Look.dp(a, 24), Look.dp(a, 12), Look.dp(a, 24), Look.dp(a, 24));
        sheet.setBackground(Look.topEdge(a, Look.PANEL, Look.GOLD));
        final View grip = new View(a);
        grip.setBackgroundColor(Look.BORDER);
        final LinearLayout.LayoutParams gripParams = new LinearLayout.LayoutParams(Look.dp(a, 36), Look.dp(a, 4));
        gripParams.gravity = Gravity.CENTER_HORIZONTAL;
        gripParams.bottomMargin = Look.dp(a, 16);
        sheet.addView(grip, gripParams);

        final LinearLayout top = new LinearLayout(a);
        top.addView(Look.seal(a, "警", 40, 22, Look.GOLD_LIGHT));
        final TextView title = Look.heading(a, Tr.t("The GPU driver can't be used"), 20);
        final LinearLayout.LayoutParams titleParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        titleParams.leftMargin = Look.dp(a, 12);
        titleParams.gravity = Gravity.CENTER_VERTICAL;
        top.addView(title, titleParams);
        sheet.addView(top);

        // Which driver, and why in words.
        final android.text.SpannableStringBuilder story = new android.text.SpannableStringBuilder(
                Tr.t("The game could not start with "));
        final int start = story.length();
        story.append(failure.label);
        story.setSpan(new android.text.style.ForegroundColorSpan(Look.WASHI), start, story.length(), 0);
        story.setSpan(new android.text.style.StyleSpan(Typeface.BOLD), start, story.length(), 0);
        story.append(".");
        if (check != null && check.vulkan != null && older(check.vulkan)) {
            story.append(" ").append(String.format(Locale.ROOT, Tr.t("On %s, this driver only offers Vulkan %s, and the game "
                    + "needs Vulkan 1.1."), gpu.isEmpty() ? Tr.t("this phone") : gpu, check.vulkan));
        } else if (failure.reason.equals(Tr.t("the game closed while it was starting with this driver"))) {
            story.append(" ").append(Tr.t("The game closed while it was starting."));
        }
        story.append(" ").append(Tr.t("The phone's own driver is back in use."));
        sheet.addView(Look.text(a, story, 14, Look.TEXT2), Ui.matchWidth(Look.dp(a, 12)));

        // What the game wrote, as written, for a report.
        final StringBuilder detail = new StringBuilder();
        if (check != null && check.vulkan != null) detail.append("Vulkan ").append(check.vulkan);
        if (check != null && check.driverText != null) detail.append(detail.length() > 0 ? " · " : "").append(check.driverText);
        if (!failure.reason.isEmpty()) detail.append(detail.length() > 0 ? "\n" : "").append(failure.reason);
        if (check != null && check.missing != null) {
            detail.append(detail.length() > 0 ? "\n" : "").append("Dawn: ").append(Tr.t("missing ")).append(check.missing);
        }
        if (detail.length() > 0) {
            final TextView code = Look.text(a, detail.toString(), 12, Look.MUTED);
            code.setTypeface(Typeface.MONOSPACE);
            code.setPadding(Look.dp(a, 12), Look.dp(a, 10), Look.dp(a, 12), Look.dp(a, 10));
            code.setBackground(Look.box(a, Look.INK, Look.RULE));
            code.setTextIsSelectable(true);
            sheet.addView(code, Ui.matchWidth(Look.dp(a, 12)));
        }

        final LinearLayout okLine = new LinearLayout(a);
        okLine.addView(new Look.Glyph(a, Look.Glyph.CHECK, Look.OK, 2.25f), new LinearLayout.LayoutParams(Look.dp(a, 18), Look.dp(a, 18)));
        final android.text.SpannableStringBuilder ok = new android.text.SpannableStringBuilder(use != null
                ? Tr.t("A driver that works is installed: ") : Tr.t("Starts with: "));
        final int okStart = ok.length();
        ok.append(use != null ? use.label() : Tr.t("System driver"));
        ok.setSpan(new android.text.style.ForegroundColorSpan(Look.WASHI), okStart, ok.length(), 0);
        ok.setSpan(new android.text.style.StyleSpan(Typeface.BOLD), okStart, ok.length(), 0);
        final TextView okText = Look.text(a, ok, 13, Look.TEXT2);
        okText.setPadding(Look.dp(a, 10), 0, 0, 0);
        okLine.addView(okText, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        sheet.addView(okLine, Ui.matchWidth(Look.dp(a, 12)));

        final TextView primary = Look.primary(a, use != null
                ? String.format(Locale.ROOT, Tr.t("Use %s and start"), use.label())
                : Tr.t("Start with the system driver"), v -> {
                    dialog.dismiss();
                    a.settings.setGpuDriver(use != null ? use.id : "");
                    save(a);
                    a.requestStart();
                });
        sheet.addView(primary, Ui.matchWidth(Look.dp(a, 16)));
        sheet.addView(Look.outline(a, Tr.t("Choose another driver"), Look.TEXT2, Look.BORDER, v -> {
            dialog.dismiss();
            a.openGpuDrivers();
        }), Ui.matchWidth(Look.dp(a, 10)));
        final TextView log = Look.link(a, Tr.t("Send the log to the developer"), v -> {
            if (AppFiles.hasFileAccess(a)) {
                LogShare.show(a);
            } else {
                Toast.makeText(a, Tr.t("Needs \"All files access\" for this app, to read the logs."), Toast.LENGTH_LONG).show();
            }
        });
        final LinearLayout.LayoutParams logParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        logParams.gravity = Gravity.CENTER_HORIZONTAL;
        logParams.topMargin = Look.dp(a, 6);
        sheet.addView(log, logParams);

        final ScrollView scroll = new ScrollView(a);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(sheet);
        dialog.setContentView(scroll);
        final Window w = dialog.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            w.setDimAmount(0.72f);
            w.setGravity(Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
            w.setLayout(Math.min(a.getResources().getDisplayMetrics().widthPixels, Look.dp(a, 560)),
                    WindowManager.LayoutParams.WRAP_CONTENT);
        }
        dialog.setOnShowListener(d -> primary.requestFocus());
        dialog.show();
    }

    private int dp(int value) {
        return Look.dp(a, value);
    }
}
