package com.fsfix.popfs;

import android.app.Activity;
import android.graphics.Rect;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import com.winlator.cmod.inputcontrols.Binding;
import com.winlator.cmod.inputcontrols.ControlElement;
import com.winlator.cmod.inputcontrols.ControlsProfile;
import com.winlator.cmod.widget.InputControlsView;
import java.lang.reflect.Field;

/**
 * Smooth swipe camera for the on-screen touch controls (Winlator's camera pad is jerky).
 * A transparent view over the right part of the game screen: a finger dragged there moves the right stick in
 * proportion to the finger's speed, smoothed every frame, and the stick glides back to the middle when the finger
 * stops or lifts. Touches that start on one of the on-screen buttons are passed through to Winlator's controls, so
 * only the empty area and Winlator's own camera pad are taken over.
 */
final class TouchCamera extends View {
    private static final String TAG = "PoPFS";
    private static final long TICK_MS = 8;

    private final Activity activity;
    private InputControlsView controls;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private int pointerId = -1;
    private float lastX, lastY;
    private float accX, accY;               // finger movement since the last tick (pixels)
    private float velX, velY;               // smoothed finger speed (pixels per second)
    private float stickX, stickY;           // value sent last
    private long lastTick, lastLog;
    private static final boolean DEBUG = false;
    private boolean ticking;
    private final float fullSpeed;          // finger speed for a full stick (pixels per second)
    private final Runnable tick = this::tick;

    private TouchCamera(Activity a, InputControlsView c) {
        super(a);
        activity = a;
        controls = c;
        float dp = a.getResources().getDisplayMetrics().density;
        fullSpeed = 330f * dp;              // about 2 inches per second on a phone gives a full turn
    }

    /** Puts the camera view over the display activity once Winlator's controls view exists (tries for a few seconds). */
    static void attachWhenReady(final Activity a) {
        final Handler h = new Handler(Looper.getMainLooper());
        final int[] tries = {0};
        h.post(new Runnable() {
            @Override public void run() {
                if (a.isFinishing() || a.isDestroyed()) return;
                InputControlsView c = controlsOf(a);
                if (c != null && c.getParent() instanceof ViewGroup && c.getProfile() != null) {
                    ViewGroup p = (ViewGroup) c.getParent();
                    for (int i = 0; i < p.getChildCount(); i++) if (p.getChildAt(i) instanceof TouchCamera) return;
                    p.addView(new TouchCamera(a, c), p.indexOfChild(c) + 1, new ViewGroup.LayoutParams(-1, -1));
                    Log.i(TAG, "touch camera on");
                    return;
                }
                if (++tries[0] < 60) h.postDelayed(this, 250);
            }
        });
    }

    private static InputControlsView controlsOf(Activity a) {
        try {
            Field f = a.getClass().getDeclaredField("inputControlsView");
            f.setAccessible(true);
            return (InputControlsView) f.get(a);
        } catch (Exception e) {
            return null;
        }
    }

    /** True when (x, y) is on an on-screen button, stick or D-pad (Winlator's camera pad does not count). */
    private boolean onControl(float x, float y) {
        ControlsProfile p = controls.getProfile();
        if (p == null || controls.getVisibility() != View.VISIBLE) return false;
        for (ControlElement e : p.getElements()) {
            if (e.getType() == ControlElement.Type.TRACKPAD) continue;
            Rect r = e.getBoundingBox();
            if (r != null && r.contains((int) x, (int) y)) return true;
        }
        return false;
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        int a = ev.getActionMasked();
        if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) {
            int i = ev.getActionIndex();
            float x = ev.getX(i), y = ev.getY(i);
            if (pointerId != -1 || x < getWidth() * 0.45f || onControl(x, y)) return a == MotionEvent.ACTION_POINTER_DOWN && pointerId != -1;
            pointerId = ev.getPointerId(i);
            lastX = x; lastY = y;
            startTicking();
            return true;
        }
        int i = pointerId == -1 ? -1 : ev.findPointerIndex(pointerId);
        if (i < 0) return pointerId != -1;
        if (a == MotionEvent.ACTION_MOVE) {
            for (int h = 0; h < ev.getHistorySize(); h++) { move(ev.getHistoricalX(i, h), ev.getHistoricalY(i, h)); }
            move(ev.getX(i), ev.getY(i));
        } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL || (a == MotionEvent.ACTION_POINTER_UP && ev.getActionIndex() == i)) {
            move(ev.getX(i), ev.getY(i));
            pointerId = -1;                  // the stick glides back in tick()
        }
        return true;
    }

    private void move(float x, float y) {
        accX += x - lastX; accY += y - lastY;
        lastX = x; lastY = y;
    }

    private void startTicking() {
        if (ticking) return;
        ticking = true;
        lastTick = SystemClock.uptimeMillis();
        ui.postDelayed(tick, TICK_MS);
    }

    private void tick() {
        long now = SystemClock.uptimeMillis();
        float dt = Math.max(0.004f, Math.min(0.05f, (now - lastTick) / 1000f));
        lastTick = now;
        // finger speed over this tick, smoothed (about 60 ms to follow a change), so the stick moves evenly between
        // the touch events instead of jumping with each one
        float k = 1f - (float) Math.exp(-dt / 0.06f);
        velX += (accX / dt - velX) * k;
        velY += (accY / dt - velY) * k;
        accX = accY = 0;
        if (pointerId == -1) {               // finger lifted: glide back to the middle (about 80 ms)
            float d = (float) Math.exp(-dt / 0.08f);
            velX *= d; velY *= d;
        }
        float sx = curve(velX / fullSpeed), sy = curve(velY / fullSpeed);
        if (DEBUG && (sx != 0 || sy != 0) && now - lastLog > 100) { lastLog = now; Log.d(TAG, "cam " + sx + " " + sy + " v " + (int) velX + " " + (int) velY); }
        if (sx != stickX) { controls.handleInputEvent(Binding.GAMEPAD_RIGHT_THUMB_RIGHT, true, sx); stickX = sx; }
        if (sy != stickY) { controls.handleInputEvent(Binding.GAMEPAD_RIGHT_THUMB_DOWN, true, sy); stickY = sy; }
        if (pointerId == -1 && sx == 0 && sy == 0) { ticking = false; return; }
        ui.postDelayed(tick, TICK_MS);
    }

    /**
     * Finger speed (1 = full) to stick: games ignore about the first fifth of a stick (deadzone), so any real movement
     * starts just past it and the rest grows smoothly to the edge.
     */
    private static float curve(float v) {
        float a = Math.min(1f, Math.abs(v));
        if (a < 0.015f) return 0f;
        a = DEADZONE + (1f - DEADZONE) * (a * (0.6f + 0.4f * a));
        return Math.copySign(Math.min(1f, a), v);
    }
    private static final float DEADZONE = 0.36f;

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        ui.removeCallbacks(tick);
        ticking = false;
    }
}
