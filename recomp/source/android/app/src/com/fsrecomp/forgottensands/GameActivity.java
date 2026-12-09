package com.fsrecomp.forgottensands;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.system.Os;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.TextView;
import org.libsdl.app.SDLActivity;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;

/** Step 37: the game's activity. SDL is linked into libmain.so; the shader compiler is its own library. */
public class GameActivity extends SDLActivity {
    /** true while the game's activity exists (SetupActivity then goes straight back to it). */
    static volatile boolean running;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // Test runs: Android/data/<package>/files/env.txt holds KEY=VALUE lines (FS_MUTE=1, FS_FPS=60, ...) that the
        // game reads as environment variables, like the PC version's test scripts. Absent for players.
        File dir = getExternalFilesDir(null);
        File env = dir != null ? new File(dir, "env.txt") : null;
        if (env != null && env.isFile()) {
            try (BufferedReader r = new BufferedReader(new FileReader(env))) {
                String line;
                while ((line = r.readLine()) != null) {
                    int eq = line.indexOf('=');
                    if (eq > 0 && !line.startsWith("#"))
                        Os.setenv(line.substring(0, eq).trim(), line.substring(eq + 1).trim(), true);
                }
            } catch (Exception ignored) {
            }
        }
        // Step 38d: Settings > GPU driver = custom: the game loads the installed driver package (see GpuDriver and
        // src/runtime/os/android_gpu_driver.cpp); without one it uses the system driver.
        if (dir != null && "custom".equals(new GameSettings(new File(dir, "settings.toml")).get("gpu_driver", "system"))) {
            GpuDriver.Info d = GpuDriver.installed(this);
            // a "trial" marker stays until the game has run 2 minutes with the custom driver (native code removes it);
            // still there = last time it froze or closed: back to the system driver, and the game says why
            File trial = new File(getFilesDir(), "gpu_driver_trial");
            try {
                if (d != null && trial.isFile()) {
                    new GameSettings(new File(dir, "settings.toml")).set("gpu_driver", "\"system\"");
                    trial.delete();
                    Os.setenv("FS_GPU_DRIVER_FAILED_LAST", d.name, true);
                    d = null;
                }
                if (d != null) {
                    trial.createNewFile();
                    Os.setenv("FS_GPU_DRIVER_MARKER", trial.getAbsolutePath(), true);
                    Os.setenv("FS_GPU_DRIVER_DIR", d.dir.getAbsolutePath() + "/", true);
                    Os.setenv("FS_GPU_DRIVER_LIB", d.library, true);
                    Os.setenv("FS_GPU_DRIVER_NAME", d.name, true);
                    String hooks = GpuDriver.hookDir(this); // libadrenotools' hook libraries, copied out of the APK
                    Os.setenv("FS_NATIVE_LIB_DIR", hooks != null ? hooks : getApplicationInfo().nativeLibraryDir + "/", true);
                }
            } catch (Exception ignored) {
            }
        }
        super.onCreate(savedInstanceState);
        running = true;
        addTouchPad(dir);
        // Settings > Show frame rate (settings.toml show_fps = true): a small counter in the top left corner, from the
        // game's own present count (nativeShownFps, updated every half second)
        if (dir != null && "true".equals(new GameSettings(new File(dir, "settings.toml")).get("show_fps", "false")) && mLayout != null) {
            final TextView fps = new TextView(this);
            fps.setTextColor(Color.YELLOW);
            fps.setShadowLayer(3, 1, 1, Color.BLACK);
            fps.setTextSize(15);
            fps.setPadding(18, 10, 18, 10);
            fps.setGravity(Gravity.START);
            RelativeLayout.LayoutParams lp = new RelativeLayout.LayoutParams(RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
            lp.addRule(RelativeLayout.ALIGN_PARENT_TOP);
            lp.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
            mLayout.addView(fps, lp);
            final Handler h = new Handler(Looper.getMainLooper());
            h.post(new Runnable() {
                @Override public void run() {
                    if (!running) return;
                    float f = 0;
                    try { f = nativeShownFps(); } catch (Throwable ignored) { }
                    String drv = "system";
                    try { drv = nativeGpuDriver(); } catch (Throwable ignored) { }
                    fps.setText(String.format(java.util.Locale.US, "%.0f fps", f) + ("system".equals(drv) ? "" : "  (" + drv + ")"));
                    h.postDelayed(this, 500);
                }
            });
        }
        startAchievementToasts();
    }

    // Step 38f (the tester: achievements): a new unlock (from the game's XUserWriteAchievements, kernel/achievements.cpp) is
    // shown for a few seconds at the top of the screen: icon, "Achievement unlocked", gamerscore and name. It takes no
    // input and covers nothing in the middle of the screen.
    private void startAchievementToasts() {
        if (mLayout == null) return;
        final float dp = getResources().getDisplayMetrics().density;
        final LinearLayout toast = new LinearLayout(this);
        toast.setOrientation(LinearLayout.HORIZONTAL);
        toast.setGravity(Gravity.CENTER_VERTICAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xE0181512);
        bg.setCornerRadius(14 * dp);
        bg.setStroke(Math.round(2 * dp), 0xFFD8B060);
        toast.setBackground(bg);
        toast.setPadding(Math.round(10 * dp), Math.round(8 * dp), Math.round(18 * dp), Math.round(8 * dp));
        final ImageView icon = new ImageView(this);
        toast.addView(icon, new LinearLayout.LayoutParams(Math.round(44 * dp), Math.round(44 * dp)));
        LinearLayout texts = new LinearLayout(this);
        texts.setOrientation(LinearLayout.VERTICAL);
        texts.setPadding(Math.round(12 * dp), 0, 0, 0);
        TextView title = new TextView(this);
        title.setText("Achievement unlocked");
        title.setTextColor(0xFFD8B060);
        title.setTextSize(12);
        final TextView name = new TextView(this);
        name.setTextColor(Color.WHITE);
        name.setTextSize(16);
        texts.addView(title);
        texts.addView(name);
        toast.addView(texts);
        toast.setVisibility(View.GONE);
        RelativeLayout.LayoutParams lp = new RelativeLayout.LayoutParams(RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
        lp.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        lp.addRule(RelativeLayout.CENTER_HORIZONTAL);
        lp.topMargin = Math.round(16 * dp);
        mLayout.addView(toast, lp);
        final Handler h = new Handler(Looper.getMainLooper());
        h.post(new Runnable() {
            @Override public void run() {
                if (!running) return;
                String n = null;
                try { n = nativePollAchievement(); } catch (Throwable t) { android.util.Log.w("FSRecomp", "achievement poll failed", t); h.postDelayed(this, 10000); return; }
                if (n == null) { h.postDelayed(this, 1000); return; }
                // "id \t name \t gamerscore \t icon path"
                String[] p = n.split("\t", -1);
                name.setText((p.length > 2 ? p[2] + " G  -  " : "") + (p.length > 1 ? p[1] : n));
                Bitmap b = p.length > 3 && !p[3].isEmpty() ? BitmapFactory.decodeFile(p[3]) : null;
                icon.setImageBitmap(b);
                icon.setVisibility(b != null ? View.VISIBLE : View.GONE);
                android.util.Log.i("FSRecomp", "achievement notice: " + n);
                toast.bringToFront();
                toast.setAlpha(0f);
                toast.setVisibility(View.VISIBLE);
                toast.animate().alpha(1f).setDuration(300);
                // the 5 s on screen are timed with the handler, not an animation delay: with Android's animations off
                // (developer options, power saving - the tester's S26) animation delays are 0 and the notice vanished at once
                h.postDelayed(() -> toast.animate().alpha(0f).setDuration(500).withEndAction(() -> toast.setVisibility(View.GONE)), 5300);
                h.postDelayed(this, 6300); // the next one (if any) after this one is gone
            }
        });
    }

    private static native String nativePollAchievement(); // Step 38f: next new unlock or null

    private static native float nativeShownFps();
    private static native String nativeGpuDriver(); // Step 38d: "system" or the custom driver's name

    // Step 37 (the tester: "add support for touch screen controls ... test this build on my galaxy s26"): the on-screen pad.
    // settings.toml touch_controls = "auto" (default: shown while no controller is used), "on" or "off".
    private TouchPadView touchPad;

    private void addTouchPad(File dir) {
        GameSettings s = dir != null ? new GameSettings(new File(dir, "settings.toml")) : null;
        String mode = s != null ? s.get("touch_controls", "auto") : "auto";
        if ("off".equals(mode) || mLayout == null) return;
        touchPad = new TouchPadView(this, s != null ? s.get("button_style", "odin") : "odin", mode,
            s != null ? s.get("touch_camera_speed", "normal") : "normal",
            s != null ? s.get("touch_camera_invert", "off") : "off");
        mLayout.addView(touchPad, new RelativeLayout.LayoutParams(RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.MATCH_PARENT));
    }

    /** true if a controller (gamepad / joystick) is connected, built in or not. */
    static boolean hasGamepad() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual()) continue;
            int src = d.getSources();
            if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK)
                return true;
        }
        return false;
    }

    private static boolean fromController(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int k = event.getKeyCode();
        if (touchPad != null && event.getAction() == KeyEvent.ACTION_DOWN && fromController(event.getSource())
                && k != KeyEvent.KEYCODE_VOLUME_UP && k != KeyEvent.KEYCODE_VOLUME_DOWN && k != KeyEvent.KEYCODE_VOLUME_MUTE)
            touchPad.controllerUsed();
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (touchPad != null && fromController(event.getSource())) {
            float m = Math.max(Math.max(Math.abs(event.getAxisValue(MotionEvent.AXIS_X)), Math.abs(event.getAxisValue(MotionEvent.AXIS_Y))),
                Math.max(Math.abs(event.getAxisValue(MotionEvent.AXIS_Z)), Math.abs(event.getAxisValue(MotionEvent.AXIS_RZ))));
            if (m > 0.4f || Math.abs(event.getAxisValue(MotionEvent.AXIS_HAT_X)) > 0.5f || Math.abs(event.getAxisValue(MotionEvent.AXIS_HAT_Y)) > 0.5f)
                touchPad.controllerUsed();
        }
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    protected void onDestroy() {
        running = false;
        super.onDestroy();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "c++_shared", "dxcompiler", "main" };
    }
}
