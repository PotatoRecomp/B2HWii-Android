package com.shiinobu.basara;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.SparseArray;
import android.util.TypedValue;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.widget.TextView;
import android.widget.Toast;

import org.libsdl.app.SDLControllerManager;

import java.util.Locale;
import java.util.TreeSet;

/**
 * Settings > Controls > Controller Test: every pad Android lists (name, ids, what it says it is, whether the
 * game gets it through SDL, the labels the app uses for it) with the keys held and the sticks moved right now,
 * and, while the game runs, what SDL made of each pad (its mapping and player port) and what the game reads
 * from it. For players to see a pad work and to send a report: Copy puts the text on the clipboard, and
 * console.log carries the same pad lines ("[android] gamepads:", "joystick added:", "controller connected:").
 *
 * The sheet takes every gamepad key and stick move. In the game (paused behind its menu) they are passed on
 * to SDL as SDLActivity would, so the SDL part shows what the game will read; the game itself acts on nothing
 * while it is paused. START held for a second (or Back, or a tap on Close) closes the sheet.
 */
final class ControllerTest {
    private ControllerTest() {}

    private static final long START_HOLD_MS = 1000;
    private static final long REFRESH_MS = 120;

    /** Keys held now, by device id (a phone's game mode can pass events with no device: id -1 or 0). */
    private final SparseArray<TreeSet<Integer>> held = new SparseArray<>();
    /** The last stick and trigger values, by device id: axis -> value. */
    private final SparseArray<SparseArray<Float>> axes = new SparseArray<>();
    private long startDownAt;

    static void show(Activity activity) {
        new ControllerTest().open(activity);
    }

    private void open(Activity activity) {
        final boolean inGame = activity instanceof GameActivity;
        final TextView text = new TextView(activity);
        text.setTypeface(android.graphics.Typeface.MONOSPACE);
        text.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        text.setTextColor(Ui.tone(activity, Ui.TEXT));
        text.setTextIsSelectable(false);
        final Sheet sheet = new Sheet(activity, Tr.t("Controller Test"),
                Tr.t("Press buttons and move the sticks: what Android and the game see shows below. Hold START to close."));
        sheet.view(text);
        final Handler handler = new Handler(Looper.getMainLooper());
        final Runnable[] refresh = new Runnable[1];
        refresh[0] = () -> {
            text.setText(report(activity));
            if (startDownAt != 0 && SystemClock.uptimeMillis() - startDownAt >= START_HOLD_MS) {
                startDownAt = 0;
                sheet.dismiss();
                return;
            }
            handler.postDelayed(refresh[0], REFRESH_MS);
        };
        sheet.onGamepad((dialog, keyCode, event) -> {
            if (keyCode == KeyEvent.KEYCODE_BACK) return false;  // Back closes, as on every sheet
            if (!fromPad(event.getDevice(), event.getSource())) return false;
            final int id = event.getDeviceId();
            TreeSet<Integer> keys = held.get(id);
            if (keys == null) held.put(id, keys = new TreeSet<>());
            if (inGame && event.getRepeatCount() == 0) toSdl(event);
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                keys.add(keyCode);
                if (keyCode == KeyEvent.KEYCODE_BUTTON_START && event.getRepeatCount() == 0) {
                    startDownAt = SystemClock.uptimeMillis();
                }
            } else if (event.getAction() == KeyEvent.ACTION_UP) {
                keys.remove(keyCode);
                if (keyCode == KeyEvent.KEYCODE_BUTTON_START) startDownAt = 0;
            }
            return true;
        }, event -> {
            if (!fromPad(event.getDevice(), event.getSource()) || event.getActionMasked() != MotionEvent.ACTION_MOVE) {
                return false;
            }
            if (inGame) toSdl(event);
            final int id = event.getDeviceId();
            SparseArray<Float> values = axes.get(id);
            if (values == null) axes.put(id, values = new SparseArray<>());
            final InputDevice device = event.getDevice();
            if (device != null) {
                for (InputDevice.MotionRange range : device.getMotionRanges()) {
                    if ((range.getSource() & InputDevice.SOURCE_CLASS_JOYSTICK) == 0) continue;
                    values.put(range.getAxis(), event.getAxisValue(range.getAxis()));
                }
            } else {
                for (int axis : new int[] {MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z, MotionEvent.AXIS_RZ,
                        MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y}) {
                    values.put(axis, event.getAxisValue(axis));
                }
            }
            return true;
        });
        sheet.actionStay(Tr.t("Copy"), false, button -> {
            final ClipboardManager clip = (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
            if (clip == null) return;
            clip.setPrimaryClip(ClipData.newPlainText("Controller test", report(activity)));
            Toast.makeText(activity, Tr.t("Copied."), Toast.LENGTH_SHORT).show();
        });
        sheet.action(Tr.t("Close"), null, true, false, null);
        sheet.onDismiss(() -> {
            handler.removeCallbacks(refresh[0]);
            // Keys still held as the sheet closes (START held to close it) let go in SDL too: their release
            // goes to the menu behind, and the game would find them held when it carries on.
            if (inGame) releaseHeld();
        });
        sheet.show();
        handler.post(refresh[0]);
    }

    /** A pad's key, as SDLActivity hands it to SDL (an SDL joystick's only). */
    private static void toSdl(KeyEvent event) {
        final int id = event.getDeviceId();
        if (!SDLControllerManager.isDeviceSDLJoystick(id)) return;
        try {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                SDLControllerManager.onNativePadDown(id, event.getKeyCode());
            } else if (event.getAction() == KeyEvent.ACTION_UP) {
                SDLControllerManager.onNativePadUp(id, event.getKeyCode());
            }
        } catch (UnsatisfiedLinkError e) {
            // no game loaded
        }
    }

    private void releaseHeld() {
        for (int i = 0; i < held.size(); ++i) {
            final int id = held.keyAt(i);
            if (!SDLControllerManager.isDeviceSDLJoystick(id)) continue;
            for (int code : held.valueAt(i)) {
                try {
                    SDLControllerManager.onNativePadUp(id, code);
                } catch (UnsatisfiedLinkError e) {
                    return;
                }
            }
            held.valueAt(i).clear();
        }
    }

    /** A pad's sticks and hat, as SDLActivity hands them to SDL. */
    private static void toSdl(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK)) return;
        try {
            SDLControllerManager.handleJoystickMotionEvent(event);
        } catch (UnsatisfiedLinkError e) {
            // no game loaded
        }
    }

    private static boolean fromPad(InputDevice device, int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD
                || (device != null && PadLayout.isPad(device));
    }

    private String report(Activity activity) {
        final StringBuilder out = new StringBuilder();
        out.append("Android\n");
        final TreeSet<Integer> listed = new TreeSet<>();
        for (int id : InputDevice.getDeviceIds()) {
            final InputDevice device = InputDevice.getDevice(id);
            if (device == null || device.isVirtual()) continue;
            final int sources = device.getSources();
            final boolean pad = PadLayout.isPad(device);
            final boolean dpad = device.isExternal() && (sources & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
            if (!pad && !dpad && held.get(id) == null) continue;
            listed.add(id);
            final boolean toSdl = SDLControllerManager.isDeviceSDLJoystick(id);
            final boolean keyboardPad = (sources & InputDevice.SOURCE_GAMEPAD) != InputDevice.SOURCE_GAMEPAD
                    && (sources & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK
                    && SDLControllerManager.isKeyboardOnlyPad(device);
            out.append(String.format(Locale.ROOT, "%s (id %d, %04x:%04x, sources 0x%x)\n", device.getName(), id,
                    device.getVendorId(), device.getProductId(), sources));
            out.append("  ").append(toSdl ? "to the game through SDL" : "not an SDL pad: its input goes to the stand-in pad")
                    .append(keyboardPad ? ", keyboard-mode pad" : "")
                    .append(", labels ").append(PadLayout.name(PadLayout.of(device))).append('\n');
            appendState(out, id, device);
        }
        // Events with no device behind them (a phone's game mode passing a pad on).
        for (int i = 0; i < held.size(); ++i) {
            final int id = held.keyAt(i);
            if (listed.contains(id) || held.valueAt(i).isEmpty() && axes.get(id) == null) continue;
            out.append(String.format(Locale.ROOT, "(no device, id %d): its input goes to the stand-in pad\n", id));
            appendState(out, id, null);
        }
        if (listed.isEmpty() && held.size() == 0) out.append("  ").append(Tr.t("No gamepad connected.")).append('\n');

        out.append("\nSDL (").append(Tr.t("what the game reads")).append(")\n");
        String sdl = null;
        if (activity instanceof GameActivity) {  // the start screen's process has no game loaded
            try {
                sdl = GameActivity.nativeGamepadReport();
            } catch (UnsatisfiedLinkError e) {
                // a libmain.so without the report
            }
        }
        if (sdl == null || sdl.isEmpty()) {
            out.append("  ").append(Tr.t("Start the game and open this test from its menu to see this part.")).append('\n');
        } else {
            out.append(sdl);
        }
        return out.toString();
    }

    private void appendState(StringBuilder out, int id, InputDevice device) {
        final int layout = PadLayout.of(device);
        final StringBuilder keys = new StringBuilder();
        final TreeSet<Integer> down = held.get(id);
        if (down != null) {
            for (int code : down) {
                if (keys.length() > 0) keys.append(' ');
                keys.append(KeyEvent.keyCodeToString(code).replace("KEYCODE_", ""));
                final String source = GamepadButtons.keySource(code);
                final String label = source != null ? PadLayout.label(layout, source) : null;
                if (label != null) keys.append('(').append(label).append(')');
            }
        }
        out.append("  keys: ").append(keys.length() > 0 ? keys : "-").append('\n');
        final StringBuilder moved = new StringBuilder();
        final SparseArray<Float> values = axes.get(id);
        if (values != null) {
            for (int i = 0; i < values.size(); ++i) {
                final float value = values.valueAt(i);
                if (Math.abs(value) < 0.1f) continue;
                if (moved.length() > 0) moved.append(' ');
                moved.append(MotionEvent.axisToString(values.keyAt(i)).replace("AXIS_", ""))
                        .append(String.format(Locale.ROOT, "=%.2f", value));
            }
        }
        out.append("  axes: ").append(moved.length() > 0 ? moved : "-").append('\n');
    }
}
