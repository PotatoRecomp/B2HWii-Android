package com.shiinobu.basara;

import android.app.Activity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.LinkedHashMap;
import java.util.Map;

/**
 * Settings > Controls > Gamepad Buttons: which gamepad button presses each Classic Controller button.
 * Saved as "a=b,b=a,..." (AppSettings.gamepadMap, Config.toml [input] gamepad_map), read by the game
 * in VirtualRemote::SetGamepadMap: the Classic button, then the gamepad button by its SDL name. ""
 * is the default layout, by position as in Dolphin.
 *
 * <p>"swap" is no Classic button: the hero swap of a one-player Tournament tag team, which the game does
 * on R and ZR pressed together. It takes one gamepad button or two held together ("rightshoulder+righttrigger",
 * the default R1 + R2), or "none".
 */
final class GamepadButtons {
    /** The Swap entry's key, and its default: R1 + R2 held together. */
    private static final String SWAP = "swap", SWAP_DEFAULT = "rightshoulder+righttrigger", NONE = "none";

    /** Classic buttons in the list's order: config key, letter, what it does in the game. */
    private static final String[][] CLASSIC = {
        {"a", "A", "SPECIAL"}, {"b", "B", "JUMP"}, {"x", "X", "SKILL"}, {"y", "Y", "ATTACK"},
        {"l", "L", "SWITCH"}, {"r", "R", "GUARD"}, {"zl", "ZL", "BASARA"}, {"zr", "ZR", "LOCK"},
        {"plus", "+", null}, {"minus", "−", null}, {"home", "HOME", null},
        {"up", "D-pad Up", null}, {"down", "D-pad Down", null}, {"left", "D-pad Left", null},
        {"right", "D-pad Right", null}, {SWAP, "Swap", "R+ZR"},
    };

    /** The default: Classic A on the right face button, B bottom, X top, Y left (SDL: a bottom, b right). */
    static final String DEFAULT = "a=b,b=a,x=y,y=x,l=lefttrigger,r=righttrigger,zl=leftshoulder,"
            + "zr=rightshoulder,plus=start,minus=back,home=guide,up=dpup,down=dpdown,left=dpleft,right=dpright,"
            + SWAP + "=" + SWAP_DEFAULT;

    /** Whether the gamepad button `source` (an SDL name) presses anything in the game, alone or in Swap's pair. */
    static boolean usesSource(AppSettings settings, String source) {
        for (String value : parse(settings.gamepadMap()).values()) {
            if (value == null) continue;
            for (String part : value.split("\\+")) {
                if (part.equals(source)) return true;
            }
        }
        return false;
    }

    private final Activity activity;
    private final AppSettings settings;
    private final Runnable changed;

    GamepadButtons(Activity activity, AppSettings settings, Runnable changed) {
        this.activity = activity;
        this.settings = settings;
        this.changed = changed;
    }

    /** One line for the settings card. */
    static String summary(AppSettings settings) {
        return settings.gamepadMap().isEmpty()
                ? Tr.t("Default: by position, like a Wii Classic Controller (A right, B bottom, X top, Y left).")
                : Tr.t("Set by you.");
    }

    /** The list of Classic buttons; tapping one asks for its gamepad button. */
    void show() {
        final Map<String, String> map = parse(settings.gamepadMap());
        layout = PadLayout.current(activity);
        final Sheet sheet = new Sheet(activity, Tr.t("Gamepad Buttons"),
                Tr.t("Tap a button, then press the gamepad button you want for it.") + " "
                        + Tr.t("Button names as on a %s pad (Settings > Controls > Button Labels).").replace("%s",
                                PadLayout.name(layout)));
        for (String[] classic : CLASSIC) {
            final String source = map.get(classic[0]);
            final boolean swap = classic[0].equals(SWAP);
            sheet.action(title(classic), source == null ? Tr.t("Not on the gamepad") : sourceName(source),
                    false, false, () -> {
                        if (swap) askSwap(classic);
                        else ask(classic);
                    });
        }
        // A pad that sends the letters printed on it instead of positions (some Nintendo-style pads SDL has no
        // mapping for) has A and B, X and Y the wrong way round in the game: one tap swaps them back.
        sheet.action(Tr.t("Swap A/B and X/Y"), Tr.t("For a pad whose A and B (or X and Y) come out the wrong way "
                + "round in the game."), false, false, () -> {
            swapFaceButtons();
            show();
        });
        sheet.action(Tr.t("Reset to Default"), null, false, true, () -> {
            settings.setGamepadMap("");
            changed.run();
            show();
        });
        sheet.action(Tr.t("Done"), null, true, false, null);
        sheet.show();
    }

    private void ask(String[] classic) {
        final Sheet sheet = new Sheet(activity, Tr.t("Press a gamepad button"), title(classic));
        final boolean[] done = {false};
        final java.util.function.Consumer<String> pick = source -> {
            if (done[0]) return;
            done[0] = true;
            assign(classic[0], source);
            sheet.dismiss();
        };
        sheet.onGamepad((dialog, keyCode, event) -> {
            if (!padKey(event)) return false;
            final String source = keySource(keyCode);
            if (source == null) return false;
            if (event.getAction() == KeyEvent.ACTION_DOWN) pick.accept(source);
            return true;
        }, event -> {
            if ((!fromGamepad(event.getSource()) && !fromGamepad(deviceSources(event.getDevice())))
                    || event.getAction() != MotionEvent.ACTION_MOVE) return false;
            final String source = motionSource(event);
            if (source != null) pick.accept(source);
            return true;
        });
        sheet.action(Tr.t("Not on the gamepad"), null, false, false, () -> assign(classic[0], null));
        sheet.action(Tr.t("Cancel"), null, false, false, null);
        sheet.onDismiss(this::show);
        sheet.show();
    }

    /** A key event from a gamepad; a keyboard-mode pad (SDLControllerManager.isKeyboardOnlyPad) counts too. */
    private static boolean padKey(KeyEvent event) {
        return fromGamepad(event.getSource()) || fromGamepad(deviceSources(event.getDevice()))
                || (event.getDevice() != null && org.libsdl.app.SDLControllerManager.isKeyboardOnlyPad(event.getDevice()));
    }

    /**
     * Swap takes one gamepad button or two pressed together: the first two pressed while any is held, saved
     * when the last one is let go.
     */
    private void askSwap(String[] classic) {
        final Sheet sheet = new Sheet(activity, Tr.t("Press a gamepad button, or two together"),
                title(classic) + "\n" + Tr.t("In a Tournament played alone with a tag team, Swap changes to your other "
                        + "hero, as R and ZR pressed together do."));
        final java.util.Set<String> held = new java.util.HashSet<>();
        final java.util.List<String> chord = new java.util.ArrayList<>();
        final boolean[] done = {false};
        final java.util.function.BiConsumer<String, Boolean> track = (source, down) -> {
            if (done[0]) return;
            if (down) {
                if (held.add(source) && !chord.contains(source) && chord.size() < 2) chord.add(source);
            } else if (held.remove(source) && held.isEmpty() && !chord.isEmpty()) {
                done[0] = true;
                assign(SWAP, String.join("+", chord));
                sheet.dismiss();
            }
        };
        sheet.onGamepad((dialog, keyCode, event) -> {
            if (!padKey(event)) return false;
            final String source = keySource(keyCode);
            if (source == null) return false;
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) track.accept(source, true);
            else if (event.getAction() == KeyEvent.ACTION_UP) track.accept(source, false);
            return true;
        }, event -> {
            if ((!fromGamepad(event.getSource()) && !fromGamepad(deviceSources(event.getDevice())))
                    || event.getAction() != MotionEvent.ACTION_MOVE) return false;
            // Triggers that only report as an axis and a hat D-pad: pressed past 0.6, let go under 0.3.
            axis(track, held, "lefttrigger",
                    Math.max(event.getAxisValue(MotionEvent.AXIS_LTRIGGER), event.getAxisValue(MotionEvent.AXIS_BRAKE)));
            axis(track, held, "righttrigger",
                    Math.max(event.getAxisValue(MotionEvent.AXIS_RTRIGGER), event.getAxisValue(MotionEvent.AXIS_GAS)));
            final float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X);
            final float hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
            axis(track, held, "dpup", -hatY);
            axis(track, held, "dpdown", hatY);
            axis(track, held, "dpleft", -hatX);
            axis(track, held, "dpright", hatX);
            return true;
        });
        sheet.action(Tr.t("Not on the gamepad"), null, false, false, () -> assign(SWAP, null));
        sheet.action(Tr.t("Cancel"), null, false, false, null);
        sheet.onDismiss(this::show);
        sheet.show();
    }

    private static void axis(java.util.function.BiConsumer<String, Boolean> track, java.util.Set<String> held,
            String source, float value) {
        if (value > 0.6f && !held.contains(source)) track.accept(source, true);
        else if (value < 0.3f && held.contains(source)) track.accept(source, false);
    }

    /** The labels the button names use (PadLayout), from the pad in hand when the list opened. */
    private int layout = PadLayout.XBOX;

    /** Classic A takes B's gamepad button and B takes A's; X and Y the same. */
    private void swapFaceButtons() {
        final Map<String, String> map = parse(settings.gamepadMap());
        final String a = map.get("a"), x = map.get("x");
        map.put("a", map.get("b"));
        map.put("b", a);
        map.put("x", map.get("y"));
        map.put("y", x);
        save(map);
    }

    /**
     * Gives `key` the gamepad button `source` (null: none); a Classic button that had it gets this one's old one.
     * Swap shares its buttons with the Classic ones (by default R1 + R2, which are ZR and R), so it trades none.
     */
    private void assign(String key, String source) {
        final Map<String, String> map = parse(settings.gamepadMap());
        final String old = map.get(key);
        if (source != null && !key.equals(SWAP)) {
            for (Map.Entry<String, String> entry : map.entrySet()) {
                if (!entry.getKey().equals(key) && !entry.getKey().equals(SWAP) && source.equals(entry.getValue())) {
                    entry.setValue(old);
                }
            }
        }
        map.put(key, source);
        save(map);
    }

    private void save(Map<String, String> map) {
        final StringBuilder text = new StringBuilder();
        for (String[] classic : CLASSIC) {
            String value = map.get(classic[0]);
            if (value == null && classic[0].equals(SWAP)) value = NONE;  // left out, Swap would be the default
            if (value == null) continue;
            if (text.length() > 0) text.append(',');
            text.append(classic[0]).append('=').append(value);
        }
        settings.setGamepadMap(text.toString());
        changed.run();
    }

    private static Map<String, String> parse(String text) {
        final Map<String, String> map = new LinkedHashMap<>();
        for (String entry : (text.isEmpty() ? DEFAULT : text).split(",")) {
            final int eq = entry.indexOf('=');
            if (eq > 0) map.put(entry.substring(0, eq).trim(), entry.substring(eq + 1).trim());
        }
        // A layout saved before Swap existed has it at the default, as the game does (VirtualRemote::SetGamepadMap).
        if (!map.containsKey(SWAP)) map.put(SWAP, SWAP_DEFAULT);
        if (NONE.equals(map.get(SWAP))) map.put(SWAP, null);
        return map;
    }

    private static String title(String[] classic) {
        if (classic[0].equals(SWAP)) return Tr.t("Swap") + "  ·  " + classic[2];
        return classic[2] == null ? classic[1] : classic[1] + "  ·  " + classic[2];
    }

    /** Cheap USB pads are joysticks whose key events arrive with the keyboard source (as SDLActivity notes). */
    private static int deviceSources(InputDevice device) {
        return device == null ? 0 : device.getSources();
    }

    private static boolean fromGamepad(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    /** Android's gamepad key codes as SDL names them (SDL's Android joystick code maps them the same way). */
    static String keySource(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A: return "a";
            case KeyEvent.KEYCODE_BUTTON_B: return "b";
            case KeyEvent.KEYCODE_BUTTON_X: return "x";
            case KeyEvent.KEYCODE_BUTTON_Y: return "y";
            case KeyEvent.KEYCODE_BUTTON_L1: return "leftshoulder";
            case KeyEvent.KEYCODE_BUTTON_R1: return "rightshoulder";
            case KeyEvent.KEYCODE_BUTTON_L2: return "lefttrigger";
            case KeyEvent.KEYCODE_BUTTON_R2: return "righttrigger";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "leftstick";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "rightstick";
            case KeyEvent.KEYCODE_BUTTON_START: return "start";
            case KeyEvent.KEYCODE_BUTTON_SELECT:
            case KeyEvent.KEYCODE_BACK: return "back";
            case KeyEvent.KEYCODE_BUTTON_MODE: return "guide";
            case KeyEvent.KEYCODE_DPAD_UP: return "dpup";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "dpdown";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "dpleft";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "dpright";
            default:
                // Generic HID pads report BUTTON_1..16; SDL numbers them as joystick buttons 20..35.
                if (keyCode >= KeyEvent.KEYCODE_BUTTON_1 && keyCode <= KeyEvent.KEYCODE_BUTTON_16) {
                    return "joy" + (20 + keyCode - KeyEvent.KEYCODE_BUTTON_1);
                }
                return null;
        }
    }

    /** Triggers that only report as an axis, and a D-pad that reports as a hat. */
    private static String motionSource(MotionEvent event) {
        if (Math.max(event.getAxisValue(MotionEvent.AXIS_LTRIGGER), event.getAxisValue(MotionEvent.AXIS_BRAKE)) > 0.6f) {
            return "lefttrigger";
        }
        if (Math.max(event.getAxisValue(MotionEvent.AXIS_RTRIGGER), event.getAxisValue(MotionEvent.AXIS_GAS)) > 0.6f) {
            return "righttrigger";
        }
        final float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X);
        final float hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (hatY < -0.5f) return "dpup";
        if (hatY > 0.5f) return "dpdown";
        if (hatX < -0.5f) return "dpleft";
        if (hatX > 0.5f) return "dpright";
        return null;
    }

    /** The gamepad button at SDL's position `source`, as the pad in hand labels it (PadLayout); "x+y" both. */
    private String sourceName(String source) {
        final int plus = source.indexOf('+');
        if (plus > 0) return sourceName(source.substring(0, plus)) + " + " + sourceName(source.substring(plus + 1));
        final String label = PadLayout.label(layout, source);
        switch (source) {
            case "a": return label + " (" + Tr.t("bottom") + ")";
            case "b": return label + " (" + Tr.t("right") + ")";
            case "x": return label + " (" + Tr.t("left") + ")";
            case "y": return label + " (" + Tr.t("top") + ")";
            case "leftstick": return label + " (" + Tr.t("left stick press") + ")";
            case "rightstick": return label + " (" + Tr.t("right stick press") + ")";
            case "leftshoulder":
            case "rightshoulder":
            case "lefttrigger":
            case "righttrigger":
            case "start":
            case "back":
            case "guide": return label;
            case "dpup": return "D-pad Up";
            case "dpdown": return "D-pad Down";
            case "dpleft": return "D-pad Left";
            case "dpright": return "D-pad Right";
            default:
                if (source.startsWith("joy")) {
                    try {
                        return Tr.t("Button") + " " + (Integer.parseInt(source.substring(3)) - 19);
                    } catch (NumberFormatException ignored) {
                    }
                }
                return source;
        }
    }
}
