// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

package org.hyprism.game;

import android.content.Context;
import android.content.SharedPreferences;

/**
 * The phone options of the game, kept in the game's own process and changed from the in-game panel
 * (GameSettingsPanel). Resolution, battery mode and lighter textures are read when the game starts,
 * so changing them asks for a restart; the control size and the pre-generation apply at once.
 */
final class GameSettings {
    /** The 3D view heights the panel offers; 0 keeps the game's own render scale. */
    static final int[] RESOLUTIONS = { 0, 540, 480, 360, 240 };

    private static int startedHeight = -1;
    private static boolean startedBattery, startedHalf;

    private GameSettings() {
    }

    // The launcher writes these too, from its own process (AndroidGameGraphics.cs).
    @SuppressWarnings("deprecation")
    private static SharedPreferences prefs(Context c) {
        return c.getApplicationContext().getSharedPreferences("game-settings", Context.MODE_MULTI_PROCESS);
    }

    /** A phone sold with 4 GB or less, where the game and the world server do not fit at desktop settings. */
    static boolean lowMemory(Context c) {
        android.app.ActivityManager.MemoryInfo info = new android.app.ActivityManager.MemoryInfo();
        ((android.app.ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE)).getMemoryInfo(info);
        return info.totalMem < 5_000_000_000L;
    }

    /**
     * Height the whole game is drawn at and scaled up from by the display; 0 is the screen's own. The
     * game keeps some thirty screen-sized buffers whatever its render scale: hundreds of megabytes at 1080p.
     */
    static int surfaceHeight(Context c) {
        return prefs(c).getInt("surfaceHeight", lowMemory(c) ? 540 : 0);
    }

    static int renderHeight(Context c) {
        return prefs(c).getInt("renderHeight", lowMemory(c) ? 540 : 0);
    }

    static boolean batterySaver(Context c) {
        return prefs(c).getBoolean("batterySaver", false);
    }

    static boolean halfTextures(Context c) {
        return prefs(c).getBoolean("halfTextures", lowMemory(c));
    }

    /** The soft shading in corners: some 5 ms of every frame on a Mali-G52. */
    static boolean ambientOcclusion(Context c) {
        return prefs(c).getBoolean("ambientOcclusion", !lowMemory(c));
    }

    /**
     * The launcher's graphics options not yet written into the game's settings: null when there are none,
     * empty when the player went back to the automatic mode.
     */
    static String pendingGraphics(Context c) {
        return prefs(c).getBoolean("graphicsPending", false) ? prefs(c).getString("graphicsOptions", "{}") : null;
    }

    static void graphicsApplied(Context c) {
        prefs(c).edit().putBoolean("graphicsPending", false).commit();
    }

    static boolean pregenerate(Context c) {
        return prefs(c).getBoolean("pregenerate", true);
    }

    /** Bedrock-style touch: a tap anywhere uses or places at the crosshair, holding breaks or attacks. */
    static boolean touchAim(Context c) {
        return prefs(c).getBoolean("touchAim", false);
    }

    /** Scale of the touch controls, 0.6 to 1.6. */
    static float controlSize(Context c) {
        return Math.max(0.6f, Math.min(1.6f, prefs(c).getFloat("controlSize", 1f)));
    }

    static void setRenderHeight(Context c, int height) {
        prefs(c).edit().putInt("renderHeight", height).apply();
    }

    static void setBatterySaver(Context c, boolean on) {
        prefs(c).edit().putBoolean("batterySaver", on).apply();
    }

    static void setHalfTextures(Context c, boolean on) {
        prefs(c).edit().putBoolean("halfTextures", on).apply();
    }

    static void setPregenerate(Context c, boolean on) {
        prefs(c).edit().putBoolean("pregenerate", on).apply();
    }

    static void setTouchAim(Context c, boolean on) {
        prefs(c).edit().putBoolean("touchAim", on).apply();
    }

    static void setControlSize(Context c, float size) {
        prefs(c).edit().putFloat("controlSize", size).apply();
    }

    /** Remembers what this run of the game started with, to tell later whether a restart is needed. */
    static void snapshot(Context c) {
        startedHeight = renderHeight(c);
        startedBattery = batterySaver(c);
        startedHalf = halfTextures(c);
    }

    static boolean restartNeeded(Context c) {
        return startedHeight >= 0
            && (renderHeight(c) != startedHeight || batterySaver(c) != startedBattery
                || halfTextures(c) != startedHalf);
    }
}
