// Copyright (C) 2026 Hyprism Launcher
// SPDX-License-Identifier: GPL-3.0-only

package org.hyprism.game;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;

/** The glyphs of the on-screen controls that have no bitmap. */
final class OverlayGlyphs {
    private OverlayGlyphs() {
    }

    // A game controller: the glyph of the button that shows and hides the controls. It dims when they are hidden.
    static void gamepad(Canvas canvas, Paint fill, Paint stroke, float x, float y, float r, int ink, int alpha) {
        stroke.setColor(ink);
        stroke.setAlpha(alpha);
        stroke.setStrokeWidth(Math.max(2f, r * 0.09f));
        fill.setColor(ink);
        fill.setAlpha(alpha);
        float w = r * 0.62f, h = r * 0.38f;
        RectF box = new RectF(x - w, y - h, x + w, y + h);
        canvas.drawRoundRect(box, h * 0.9f, h * 0.9f, stroke);
        // D-pad on the left.
        float arm = r * 0.17f, t = r * 0.055f;
        canvas.drawRect(x - w * 0.55f - arm, y - t, x - w * 0.55f + arm, y + t, fill);
        canvas.drawRect(x - w * 0.55f - t, y - arm, x - w * 0.55f + t, y + arm, fill);
        // Two buttons on the right.
        canvas.drawCircle(x + w * 0.38f, y - h * 0.2f, r * 0.065f, fill);
        canvas.drawCircle(x + w * 0.6f, y + h * 0.25f, r * 0.065f, fill);
        stroke.setAlpha(255);
        fill.setAlpha(255);
    }

    // Three sliders: the glyph of the settings button, which has no bitmap.
    static void sliders(Canvas canvas, Paint fill, Paint stroke, float x, float y, float r, int ink) {
        stroke.setColor(ink);
        stroke.setStrokeWidth(Math.max(2f, r * 0.09f));
        stroke.setStrokeCap(Paint.Cap.ROUND);
        fill.setColor(ink);
        float w = r * 0.58f;
        float[] ys = { -0.34f * r, 0f, 0.34f * r };
        float[] ks = { -0.30f, 0.34f, -0.04f };
        for (int i = 0; i < 3; i++) {
            canvas.drawLine(x - w, y + ys[i], x + w, y + ys[i], stroke);
            canvas.drawCircle(x + ks[i] * w * 1.6f, y + ys[i], r * 0.13f, fill);
        }
        stroke.setStrokeCap(Paint.Cap.BUTT);
    }

    // A diamond whose edges climb in square steps, n steps per side.
    static void stairDiamond(Path shape, float cx, float cy, float r, int n) {
        float s = r / n, x = cx, y = cy - r;
        shape.reset();
        shape.moveTo(x, y);
        for (int i = 0; i < n; i++) { x += s; shape.lineTo(x, y); y += s; shape.lineTo(x, y); }
        for (int i = 0; i < n; i++) { y += s; shape.lineTo(x, y); x -= s; shape.lineTo(x, y); }
        for (int i = 0; i < n; i++) { x -= s; shape.lineTo(x, y); y -= s; shape.lineTo(x, y); }
        for (int i = 0; i < n; i++) { y -= s; shape.lineTo(x, y); x += s; shape.lineTo(x, y); }
        shape.close();
    }
}
