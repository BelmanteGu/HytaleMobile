// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

package org.hyprism.game;

import android.os.Handler;

/**
 * The game's selection wheels (emotes and utility items) by touch. A wheel exists only while its button is
 * held and the right stick points at an entry; letting go of the button takes it. A tap on the icon holds
 * the button, a finger on the wheel points the stick there, and lifting that finger lets go. A second tap
 * on the icon closes the wheel.
 */
final class SelectorWheel {
    private final Handler handler;
    private final Runnable centre = () -> stick(0, 0);
    private int button = -1; // held while the wheel is open

    SelectorWheel(Handler handler) {
        this.handler = handler;
    }

    /** While this is true the wheel's own cursor must not be taken for a menu. */
    boolean isOpen() {
        return button >= 0;
    }

    void open(int gamepadButton) {
        handler.removeCallbacks(centre);
        stick(0, 0);
        button = gamepadButton;
        GamepadOverlay.nativeButton(button, true);
    }

    /** Points at the entry under a finger dx, dy away from the middle of the screen; dead is the hub's radius. */
    void point(float dx, float dy, float dead) {
        float length = (float) Math.hypot(dx, dy);
        if (length < dead)
            stick(0, 0);
        else
            stick(dx / length, dy / length);
    }

    /** Shows the next or the previous page of entries. */
    void turnPage(boolean next) {
        int trigger = next ? GamepadOverlay.RIGHT_TRIGGER : GamepadOverlay.LEFT_TRIGGER;
        GamepadOverlay.nativeAxis(trigger, GamepadOverlay.AXIS_MAX);
        handler.postDelayed(() -> GamepadOverlay.nativeAxis(trigger, GamepadOverlay.AXIS_MIN), 90);
    }

    /** Lets go of the button, which takes the entry pointed at. The stick stays until the game has seen it. */
    void choose() {
        if (button < 0)
            return;
        GamepadOverlay.nativeButton(button, false);
        button = -1;
        handler.postDelayed(centre, 120);
    }

    /** Closes the wheel with nothing pointed at. */
    void close() {
        if (button < 0)
            return;
        stick(0, 0);
        int held = button;
        button = -1;
        handler.postDelayed(() -> GamepadOverlay.nativeButton(held, false), 60);
    }

    private static void stick(float x, float y) {
        GamepadOverlay.nativeAxis(GamepadOverlay.RIGHT_X, (int) (x * GamepadOverlay.AXIS_MAX));
        GamepadOverlay.nativeAxis(GamepadOverlay.RIGHT_Y, (int) (y * GamepadOverlay.AXIS_MAX));
    }
}
