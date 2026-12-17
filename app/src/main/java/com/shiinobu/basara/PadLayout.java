package com.shiinobu.basara;

import android.content.Context;
import android.view.InputDevice;

import java.util.Locale;

/**
 * The letters printed on a gamepad's buttons. Android's gamepad key codes and SDL's gamepad buttons go by
 * position: BUTTON_A and SDL's "a" are the bottom face button, B the right one, X the left one and Y the top
 * one, and Android's own key layouts for Nintendo and Sony pads put them there too. The letters on the pad
 * differ: an Xbox-style pad has A at the bottom, a PlayStation pad Cross, and a Nintendo pad (Switch Pro,
 * Joy-Con, an 8BitDo in Switch mode, which says it is a Pro Controller) B, with A on the right. The app's
 * button hints ("A Select") and Gamepad Buttons name each position as the pad in hand labels it, so a
 * Nintendo pad reads "B Select". Settings > Controls > Button Labels picks one by hand (a pad that says
 * nothing about itself, a Nintendo-style pad from another maker).
 *
 * The game itself is not changed by this: it reads SDL's positions, so its Classic A is on the right face
 * button of every pad, which is where a Classic Controller (and a Nintendo pad) has its A.
 */
final class PadLayout {
    private PadLayout() {}

    static final int XBOX = 0, PLAYSTATION = 1, NINTENDO = 2;

    /** The layout `device` is labelled with, by its USB ids and name; Xbox letters when it says nothing. */
    static int of(InputDevice device) {
        if (device == null) return XBOX;
        final int vendor = device.getVendorId();
        final String name = device.getName() == null ? "" : device.getName().toLowerCase(Locale.ROOT);
        if (vendor == 0x057e || name.contains("nintendo") || name.contains("joy-con") || name.contains("switch")
                || name.equals("pro controller")) {
            return NINTENDO;
        }
        if (vendor == 0x054c || name.contains("dualshock") || name.contains("dualsense") || name.contains("playstation")
                || name.contains("ps3") || name.contains("ps4") || name.contains("ps5")) {
            return PLAYSTATION;
        }
        return XBOX;
    }

    /** True for a gamepad or joystick Android lists (not the phone's own keys). */
    static boolean isPad(InputDevice device) {
        if (device == null || device.isVirtual()) return false;
        final int sources = device.getSources();
        return (sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || org.libsdl.app.SDLControllerManager.isKeyboardOnlyPad(device);
    }

    /** The layout for the hints: Button Labels when set, else the first connected pad's, else Xbox letters. */
    static int current(Context context) {
        final int chosen = new AppSettings(context).padLabels();
        if (chosen >= 0) return chosen;
        for (int id : InputDevice.getDeviceIds()) {
            final InputDevice device = InputDevice.getDevice(id);
            if (device != null && device.isExternal() && isPad(device)) return of(device);
        }
        return XBOX;
    }

    static String name(int layout) {
        switch (layout) {
            case PLAYSTATION: return "PlayStation";
            case NINTENDO: return "Nintendo";
            default: return "Xbox";
        }
    }

    /** The bottom face button's label: Android's confirm key (BUTTON_A) in the app's menus. */
    static String confirm(int layout) {
        return label(layout, "a");
    }

    /** The right face button's label: Android's back key (BUTTON_B) in the app's menus. */
    static String back(int layout) {
        return label(layout, "b");
    }

    /** What `layout` prints on the button at SDL's position `source` (Gamepad Buttons' names); null if none. */
    static String label(int layout, String source) {
        final int i = layout == PLAYSTATION ? 1 : layout == NINTENDO ? 2 : 0;
        switch (source) {
            case "a": return new String[] {"A", "×", "B"}[i];
            case "b": return new String[] {"B", "○", "A"}[i];
            case "x": return new String[] {"X", "□", "Y"}[i];
            case "y": return new String[] {"Y", "△", "X"}[i];
            case "leftshoulder": return new String[] {"LB", "L1", "L"}[i];
            case "rightshoulder": return new String[] {"RB", "R1", "R"}[i];
            case "lefttrigger": return new String[] {"LT", "L2", "ZL"}[i];
            case "righttrigger": return new String[] {"RT", "R2", "ZR"}[i];
            case "leftstick": return new String[] {"LS", "L3", "L-stick"}[i];
            case "rightstick": return new String[] {"RS", "R3", "R-stick"}[i];
            case "back": return new String[] {"View / Back", "Share / Create", "−"}[i];
            case "start": return new String[] {"Menu / Start", "Options", "+"}[i];
            case "guide": return new String[] {"Xbox / Guide", "PS", "Home"}[i];
            default: return null;
        }
    }
}
