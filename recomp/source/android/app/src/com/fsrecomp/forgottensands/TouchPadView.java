package com.fsrecomp.forgottensands;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.system.Os;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

/**
 * Step 37 (the tester: "add support for touch screen controls"): an on-screen pad drawn over the game. It feeds the game
 * like a controller (pad 0) through nativeTouchPad(); a real controller still works next to it.
 *
 * Layout (landscape, sized by the screen height so it fits phones and handhelds alike):
 *   left half, lower part:  a floating stick (where the thumb lands is its centre) = left stick (move)
 *   right side, bottom:     four face buttons (game A bottom, B right, X left, Y top), labelled like the chosen
 *                           button pictures (Odin: B bottom, A right, Y left, X top)
 *   right half, elsewhere:  swipe = camera (follows the finger: turn speed comes from how fast the finger moves,
 *                           Step 37v; settings.toml touch_camera_speed = "slow" | "normal" | "fast")
 *   left side, middle:      d-pad (powers)
 *   top corners:            L1/L2 and R1/R2 (bumpers / triggers)
 *   top middle:             SELECT (upgrade menu) and START (pause)
 *
 * Mode "auto": shown while nobody uses a controller (hidden at the first controller button, back at the next touch).
 */
public final class TouchPadView extends View {
    // XInput button bits (plus two of our own for the triggers), as the native side expects them
    static final int DPAD_UP = 0x1, DPAD_DOWN = 0x2, DPAD_LEFT = 0x4, DPAD_RIGHT = 0x8, START = 0x10, BACK = 0x20,
        LB = 0x100, RB = 0x200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000, LT = 0x10000, RT = 0x20000;

    private static native void nativeTouchPad(int buttons, float lx, float ly, float rx, float ry);

    private static final class Btn {
        final int bit; final String label; final boolean round;
        final RectF r = new RectF();
        float cx, cy, rad;
        Btn(int bit, String label, boolean round) { this.bit = bit; this.label = label; this.round = round; }
        boolean hit(float x, float y) {
            if (round) { float dx = x - cx, dy = y - cy, h = rad * 1.3f; return dx * dx + dy * dy <= h * h; }
            float m = rad * 0.3f;
            return x >= r.left - m && x <= r.right + m && y >= r.top - m && y <= r.bottom + m;
        }
    }

    private final Btn[] buttons;
    private final Btn[] face = new Btn[4];   // bottom, right, left, top
    private final Btn[] dpad = new Btn[4];   // up, down, left, right
    private final boolean auto;
    private boolean shown;

    // per finger (pointer id below 16): 0 none, 1 stick, 2 camera, 3 button
    private final int[] role = new int[16];
    private final float[] downX = new float[16], downY = new float[16], curX = new float[16], curY = new float[16];
    private final Btn[] fingerBtn = new Btn[16];

    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG),
        text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private float u, stickRad, stickHomeX, stickHomeY;
    private int lastButtons = -1;
    // Step 37v (the tester, S26: "camera ... moves way too fast"): the camera finger used to be a stick (full turn speed
    // after 10% of the screen height, about 6 mm on a phone, and it kept turning while the finger rested).
    // Now the finger's speed is turned into the right stick: the camera follows the swipe and stops when the finger
    // stops. camV* = smoothed finger speed in % of the screen height per second, camT = time of its last move.
    private final float[] camVX = new float[16], camVY = new float[16];
    private final long[] camT = new long[16];
    private final float camFull;                 // finger speed (% of screen height per second) = full stick
    private final float camInvX, camInvY;        // -1 = inverted (touch_camera_invert)
    private static final float CAM_DEADZONE = 0.26f; // the game ignores smaller right stick values (XInput's 8689)
    private final Runnable camStop = new Runnable() {
        @Override public void run() {
            long now = SystemClock.uptimeMillis();
            boolean moving = false;
            for (int id = 0; id < role.length; id++) {
                if (role[id] != 2) continue;
                if (now - camT[id] >= 45) { camVX[id] = 0; camVY[id] = 0; } else moving = true;
            }
            send();
            if (moving) postDelayed(this, 20);
        }
    };
    private float lastLx, lastLy, lastRx, lastRy;
    // tests only: env.txt FS_LOG_TOUCH=1 logs every change of what the pad sends (logcat tag FSTouch)
    private static final boolean LOG_TOUCH = Os.getenv("FS_LOG_TOUCH") != null;

    TouchPadView(Context context, String style, String mode, String cameraSpeed, String cameraInvert) {
        super(context);
        camFull = "slow".equals(cameraSpeed) ? 220f : "fast".equals(cameraSpeed) ? 85f : 140f;
        // Step 37x (the tester: "an option to invert camera movement with the finger"): settings.toml touch_camera_invert =
        // "off" | "vertical" | "horizontal" | "both" flips the swipe camera only (a real controller is unchanged).
        camInvX = "horizontal".equals(cameraInvert) || "both".equals(cameraInvert) ? -1f : 1f;
        camInvY = "vertical".equals(cameraInvert) || "both".equals(cameraInvert) ? -1f : 1f;
        auto = !"on".equals(mode);
        final boolean ps = "playstation".equals(style), xbox = "xbox".equals(style);
        final String sA = xbox ? "A" : ps ? "✕" : "B";   // bottom (game A)
        final String sB = xbox ? "B" : ps ? "○" : "A";   // right (game B)
        final String sX = xbox ? "X" : ps ? "□" : "Y";   // left (game X)
        final String sY = xbox ? "Y" : ps ? "△" : "X";   // top (game Y)
        face[0] = new Btn(A, sA, true); face[1] = new Btn(B, sB, true); face[2] = new Btn(X, sX, true); face[3] = new Btn(Y, sY, true);
        dpad[0] = new Btn(DPAD_UP, "▲", true); dpad[1] = new Btn(DPAD_DOWN, "▼", true);
        dpad[2] = new Btn(DPAD_LEFT, "◀", true); dpad[3] = new Btn(DPAD_RIGHT, "▶", true);
        buttons = new Btn[] { face[0], face[1], face[2], face[3], dpad[0], dpad[1], dpad[2], dpad[3],
            new Btn(LT, xbox ? "LT" : "L2", false), new Btn(LB, xbox ? "LB" : "L1", false),
            new Btn(RT, xbox ? "RT" : "R2", false), new Btn(RB, xbox ? "RB" : "R1", false),
            new Btn(BACK, xbox ? "BACK" : "SELECT", false), new Btn(START, "START", false) };
        stroke.setStyle(Paint.Style.STROKE);
        fill.setStyle(Paint.Style.FILL);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.DEFAULT_BOLD);
        shown = !auto || !GameActivity.hasGamepad();
    }

    /** A controller button or stick was used: in auto mode the pad hides until the screen is touched again. */
    void controllerUsed() {
        if (!auto || !shown) return;
        shown = false;
        for (int i = 0; i < role.length; i++) { role[i] = 0; fingerBtn[i] = null; }
        send();
        invalidate();
    }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        super.onSizeChanged(w, h, ow, oh);
        layoutPad(w, h);
    }

    private void layoutPad(int w, int h) {
        u = Math.min(w, h) / 100f;
        float left = 0, right = 0;
        WindowInsets wi = getRootWindowInsets();
        DisplayCutout dc = wi != null ? wi.getDisplayCutout() : null;
        if (dc != null) { left = dc.getSafeInsetLeft(); right = dc.getSafeInsetRight(); }
        float inset = 4 * u;
        float l = left + inset, r = w - right - inset;
        stroke.setStrokeWidth(Math.max(2f, 0.45f * u));
        // left stick
        stickRad = 15 * u;
        stickHomeX = l + 20 * u; stickHomeY = h - 24 * u;
        // face buttons
        float fcx = r - 22 * u, fcy = h - 26 * u, off = 11.5f * u, br = 8 * u;
        place(face[0], fcx, fcy + off, br); place(face[1], fcx + off, fcy, br);
        place(face[2], fcx - off, fcy, br); place(face[3], fcx, fcy - off, br);
        // d-pad
        float dcx = l + 14 * u, dcy = 44 * u, doff = 8 * u, dr = 5.2f * u;
        place(dpad[0], dcx, dcy - doff, dr); place(dpad[1], dcx, dcy + doff, dr);
        place(dpad[2], dcx - doff, dcy, dr); place(dpad[3], dcx + doff, dcy, dr);
        // shoulders: triggers above bumpers
        float pw = 18 * u, ph = 8 * u;
        pill(buttons[8], l, 11 * u, pw, ph); pill(buttons[9], l, 21 * u, pw, ph);
        pill(buttons[10], r - pw, 11 * u, pw, ph); pill(buttons[11], r - pw, 21 * u, pw, ph);
        // select / start
        float sw = 17 * u, sh = 7 * u;
        pill(buttons[12], w / 2f - sw - 3 * u, 3 * u, sw, sh); pill(buttons[13], w / 2f + 3 * u, 3 * u, sw, sh);
    }

    private static void place(Btn b, float cx, float cy, float rad) {
        b.cx = cx; b.cy = cy; b.rad = rad; b.r.set(cx - rad, cy - rad, cx + rad, cy + rad);
    }

    private static void pill(Btn b, float x, float y, float w, float h) {
        b.r.set(x, y, x + w, y + h); b.cx = x + w / 2; b.cy = y + h / 2; b.rad = h / 2;
    }

    private Btn buttonAt(float x, float y) {
        for (Btn b : buttons) if (b.hit(x, y)) return b;
        return null;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (!shown) {
            shown = true;   // first touch after a controller was used: show the pad (this touch already counts)
            invalidate();
        }
        final int action = e.getActionMasked();
        final int idx = e.getActionIndex();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                int id = e.getPointerId(idx);
                if (id >= role.length) break;
                float x = e.getX(idx), y = e.getY(idx);
                downX[id] = curX[id] = x; downY[id] = curY[id] = y;
                Btn b = buttonAt(x, y);
                if (b != null) { role[id] = 3; fingerBtn[id] = b; }
                else if (x < getWidth() * 0.5f && y > getHeight() * 0.55f) role[id] = 1;
                else if (x >= getWidth() * 0.5f) { role[id] = 2; camVX[id] = 0; camVY[id] = 0; camT[id] = e.getEventTime(); }
                else role[id] = 0;
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); i++) {
                    int id = e.getPointerId(i);
                    if (id >= role.length) continue;
                    if (role[id] == 2 && u > 0) {
                        long t = e.getEventTime();
                        float dt = Math.max(4f, t - camT[id]) / 1000f;
                        float vx = (e.getX(i) - curX[id]) / u / dt, vy = (e.getY(i) - curY[id]) / u / dt;
                        camVX[id] = camVX[id] * 0.4f + vx * 0.6f; camVY[id] = camVY[id] * 0.4f + vy * 0.6f;
                        camT[id] = t;
                        removeCallbacks(camStop);
                        postDelayed(camStop, 50);
                    }
                    curX[id] = e.getX(i); curY[id] = e.getY(i);
                    // a finger may slide from one face button / d-pad arrow to the next
                    if (role[id] == 3 && fingerBtn[id] != null && fingerBtn[id].round) {
                        Btn b = buttonAt(curX[id], curY[id]);
                        if (b != null && b.round) fingerBtn[id] = b;
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                int id = e.getPointerId(idx);
                if (id < role.length) { role[id] = 0; fingerBtn[id] = null; }
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                for (int i = 0; i < role.length; i++) { role[i] = 0; fingerBtn[i] = null; }
                break;
        }
        send();
        invalidate();
        return true;
    }

    private void send() {
        int bits = 0;
        float lx = 0, ly = 0, rx = 0, ry = 0;
        for (int id = 0; id < role.length; id++) {
            if (role[id] == 3 && fingerBtn[id] != null) bits |= fingerBtn[id].bit;
            else if (role[id] == 1) {
                float dx = (curX[id] - downX[id]) / stickRad, dy = (curY[id] - downY[id]) / stickRad;
                float m = (float) Math.sqrt(dx * dx + dy * dy);
                if (m > 1) { dx /= m; dy /= m; }
                lx = dx; ly = dy;
            } else if (role[id] == 2) {
                rx = camInvX * camStick(camVX[id]);
                ry = camInvY * camStick(camVY[id]);
            }
        }
        if (bits == lastButtons && lx == lastLx && ly == lastLy && rx == lastRx && ry == lastRy) return;
        lastButtons = bits; lastLx = lx; lastLy = ly; lastRx = rx; lastRy = ry;
        if (LOG_TOUCH)
            Log.i("FSTouch", String.format(java.util.Locale.US, "t %d buttons 0x%x left %.2f %.2f right %.3f %.3f",
                SystemClock.uptimeMillis(), bits, lx, ly, rx, ry));
        try { nativeTouchPad(bits, lx, ly, rx, ry); } catch (Throwable ignored) { }
    }

    /** Finger speed (% of the screen height per second) to a stick value, past the game's dead zone. */
    private float camStick(float v) {
        float a = Math.abs(v) / camFull;
        if (a < 0.03f) return 0;
        a = Math.min(1f, CAM_DEADZONE + (1f - CAM_DEADZONE) * a);
        return v < 0 ? -a : a;
    }

    @Override
    protected void onDraw(Canvas c) {
        if (!shown) return;
        if (u == 0) layoutPad(getWidth(), getHeight());
        // left stick: base at home, or where the thumb landed
        float bx = stickHomeX, by = stickHomeY, kx = bx, ky = by;
        for (int id = 0; id < role.length; id++) {
            if (role[id] != 1) continue;
            bx = downX[id]; by = downY[id];
            float dx = curX[id] - bx, dy = curY[id] - by, m = (float) Math.sqrt(dx * dx + dy * dy);
            if (m > stickRad) { dx *= stickRad / m; dy *= stickRad / m; }
            kx = bx + dx; ky = by + dy;
        }
        fill.setColor(Color.argb(40, 255, 255, 255));
        stroke.setColor(Color.argb(110, 255, 255, 255));
        c.drawCircle(bx, by, stickRad, fill);
        c.drawCircle(bx, by, stickRad, stroke);
        fill.setColor(Color.argb(90, 255, 255, 255));
        c.drawCircle(kx, ky, 7 * u, fill);
        int pressed = lastButtons < 0 ? 0 : lastButtons;
        for (Btn b : buttons) {
            boolean on = (pressed & b.bit) != 0;
            fill.setColor(Color.argb(on ? 120 : 35, 255, 255, 255));
            stroke.setColor(Color.argb(on ? 200 : 110, 255, 255, 255));
            text.setColor(Color.argb(on ? 255 : 170, 255, 255, 255));
            if (b.round) {
                c.drawCircle(b.cx, b.cy, b.rad, fill);
                c.drawCircle(b.cx, b.cy, b.rad, stroke);
            } else {
                c.drawRoundRect(b.r, b.rad, b.rad, fill);
                c.drawRoundRect(b.r, b.rad, b.rad, stroke);
            }
            float size = b.round ? (b.rad > 6 * u ? 6.2f * u : 3.6f * u) : 3.8f * u;
            text.setTextSize(size);
            c.drawText(b.label, b.cx, b.cy - (text.descent() + text.ascent()) / 2, text);
        }
    }
}
