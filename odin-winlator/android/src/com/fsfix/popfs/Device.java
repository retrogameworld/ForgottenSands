package com.fsfix.popfs;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.provider.Settings;
import android.view.Display;
import android.view.WindowManager;
import org.json.JSONObject;

final class Device {
    Device() {
    }

    static String soc() {
        String str = Build.VERSION.SDK_INT >= 31 ? Build.SOC_MODEL : "";
        return ((str != null ? str : "") + " " + Build.HARDWARE + " " + Build.BOARD + " " + Build.MODEL).toUpperCase();
    }

    static boolean isGen2() {
        String strSoc = soc();
        return strSoc.contains("SM8550") || strSoc.contains("QCS8550") || strSoc.contains("KALAMA") || strSoc.contains("ODIN2");
    }

    static boolean isElite() {
        String strSoc = soc();
        return strSoc.contains("SM8750") || strSoc.contains("CQ8725") || strSoc.contains(" SUN ") || strSoc.contains("ODIN3");
    }

    static boolean odinPrintedLayout() {
        String upperCase = (Build.MANUFACTURER + " " + Build.MODEL + " " + Build.BRAND).toUpperCase();
        return upperCase.contains("ODIN") || upperCase.contains("AYN");
    }

    static float maxRefresh(Context context) {
        Display defaultDisplay = ((WindowManager) context.getSystemService("window")).getDefaultDisplay();
        float refreshRate = defaultDisplay.getRefreshRate();
        for (Display.Mode mode : defaultDisplay.getSupportedModes()) {
            refreshRate = Math.max(refreshRate, mode.getRefreshRate());
        }
        return refreshRate;
    }

    static float chosenRefresh(Context context) {
        try {
            float f = Settings.System.getFloat(context.getContentResolver(), "peak_refresh_rate", 0.0f);
            if (f > 1.0f) {
                return Math.min(f, maxRefresh(context));
            }
        } catch (Exception e) {
        }
        return ((WindowManager) context.getSystemService("window")).getDefaultDisplay().getRefreshRate();
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("popfs_settings", 0);
    }

    static String buttons(Context context) {
        String string = prefs(context).getString("buttons", odinPrintedLayout() ? "odin" : "xbox");
        return (string.equals("ps") || string.equals("xbox") || string.equals("odin")) ? string : "xbox";
    }

    static void setButtons(Context context, String str) {
        prefs(context).edit().putString("buttons", str).apply();
    }

    static boolean showFps(Context context) {
        return prefs(context).getBoolean("show_fps", false);
    }

    static boolean perfOverlay(Context context) {
        return prefs(context).getBoolean("perf_overlay", false);
    }

    static void setPerfOverlay(Context context, boolean z) {
        prefs(context).edit().putBoolean("perf_overlay", z).apply();
    }

    static void setShowFps(Context context, boolean z) {
        prefs(context).edit().putBoolean("show_fps", z).apply();
    }

    static boolean canDo120(Context context) {
        return isElite() && chosenRefresh(context) >= 119.0f;
    }

    /** HD movie overlay (the 1080p/120 fps videos) only on the 120 Hz handheld (Odin 3); phones play the game's own
     *  videos - on the S26 the overlay plus the game's start-up made the first seconds crawl (2026-11-30). */
    static boolean hdMovies(Context context) {
        return canDo120(context);
    }

    static int frameCap(Context context) {
        return (canDo120(context) && prefs(context).getInt("fps", 120) >= 120) ? 120 : 60;
    }

    static void setFrameCap(Context context, int i) {
        prefs(context).edit().putInt("fps", i).apply();
    }

    static int quality(Context context) {
        return Math.max(0, Math.min(2, prefs(context).getInt("quality", 2)));
    }

    static void setQuality(Context context, int i) {
        prefs(context).edit().putInt("quality", i).apply();
    }

    static int renderHeight(Context context) {
        return prefs(context).getInt("render_height", 1080) == 900 ? 900 : 1080;
    }

    static void setRenderHeight(Context context, int i) {
        prefs(context).edit().putInt("render_height", i).apply();
    }

    static void useFastestScreenMode(Activity activity) {
        try {
            if (canDo120(activity)) {
                Display defaultDisplay = activity.getWindowManager().getDefaultDisplay();
                Display.Mode mode = defaultDisplay.getMode();
                Display.Mode mode2 = null;
                for (Display.Mode mode3 : defaultDisplay.getSupportedModes()) {
                    if (mode3.getPhysicalWidth() == mode.getPhysicalWidth() && mode3.getPhysicalHeight() == mode.getPhysicalHeight() && (mode2 == null || mode3.getRefreshRate() > mode2.getRefreshRate() + 0.5f)) {
                        mode2 = mode3;
                    }
                }
                if (mode2 == null) {
                    return;
                }
                WindowManager.LayoutParams attributes = activity.getWindow().getAttributes();
                if (attributes.preferredDisplayModeId != mode2.getModeId()) {
                    attributes.preferredDisplayModeId = mode2.getModeId();
                    activity.getWindow().setAttributes(attributes);
                }
            }
        } catch (Exception e) {
        }
    }

    /** Qualcomm Snapdragon (Adreno GPU): the bundled Turnip driver works there; other GPUs use their own driver. */
    static boolean isQualcomm() {
        String m = Build.VERSION.SDK_INT >= 31 ? (Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL) : "";
        String all = (m + " " + Build.HARDWARE + " " + Build.BOARD).toUpperCase();
        return all.contains("QTI") || all.contains("QUALCOMM") || all.contains("QCOM") || isElite() || isGen2()
                || all.matches(".*\\bSM[678]\\d{3}.*");
    }

    /** A real game controller is connected (the Odin's own controls count). */
    static boolean hasController() {
        for (int id : android.view.InputDevice.getDeviceIds()) {
            android.view.InputDevice d = android.view.InputDevice.getDevice(id);
            if (d != null && !d.isVirtual() && com.winlator.cmod.inputcontrols.ControllerManager.isGameController(d)) return true;
        }
        return false;
    }

    /** On-screen touch controls: "auto" (when no controller is connected), "on" or "off". */
    static String touchControls(Context context) {
        String v = prefs(context).getString("touch_controls", "auto");
        return (v.equals("on") || v.equals("off")) ? v : "auto";
    }

    static boolean showTouchControls(Context context) {
        String t = touchControls(context);
        return t.equals("on") || (t.equals("auto") && !hasController());
    }

    /** GPU driver choice: "auto" (Turnip on Snapdragon, the phone's own driver elsewhere), "turnip" or "system". */
    static String gpuDriver(Context context) {
        String v = prefs(context).getString("gpu_driver", "auto");
        return (v.equals("turnip") || v.equals("system")) ? v : "auto";
    }

    static void setGpuDriver(Context context, String v) {
        prefs(context).edit().putString("gpu_driver", v).apply();
    }

    static String bundledDriver(Context context) {
        String g = gpuDriver(context);
        if (g.equals("system")) return null;
        if (g.equals("turnip") || isQualcomm()) return "turnip_t26";
        return null;
    }

    static void apply(Context context, JSONObject jSONObject) throws Exception {
        String strBundledDriver = bundledDriver(context);
        // Strict float emulation = Direct3D 9's 0 x anything = 0, like the PC: the torch light that shows through a wall as
        // a soft glow on the PC showed as a hard line on Android (Odin and S26, 2026-11-30).
        // (Turnip only for now: on the S26 it cost 32 vs 40 fps right after the logos.)
        String dxvk = "d3d9.floatEmulation=Strict";
        if (strBundledDriver == null) {
            // The phone's own driver: Samsung's Xclipse driver fails vkCreateGraphicsPipelines with DXVK's graphics
            // pipeline libraries (S26, 2026-11-30) and the game aborts; without them it runs.
            dxvk = "dxvk.enableGraphicsPipelineLibrary=False";
        }
        jSONObject.put("envVars", jSONObject.getString("envVars") + " DXVK_CONFIG=" + dxvk);
        if (strBundledDriver != null) {
            jSONObject.put("graphicsDriverConfig", "version=" + strBundledDriver + ";blacklistedExtensions=;maxDeviceMemory=0;adrenotoolsTurnip=1;frameSync=Always");
        }
    }
}
