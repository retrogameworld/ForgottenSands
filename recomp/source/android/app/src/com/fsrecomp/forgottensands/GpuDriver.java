package com.fsrecomp.forgottensands;

import android.content.Context;
import android.net.Uri;

import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Step 38d (GitHub #1, Retroid Pocket 5 / Adreno 650): a custom Vulkan driver for GPUs whose own driver lacks what the
 * game needs (Adreno 6xx and 730: no 64-bit shader integers). The player picks a driver package (.zip, the format Android
 * emulators use: a meta.json with "name", "driverVersion", "libraryName" and the driver library, e.g. Mesa Turnip) in
 * Settings; it is unpacked into the app's private folder (libraries cannot be loaded from shared storage) and the
 * game loads it through libadrenotools (src/runtime/os/android_gpu_driver.cpp). Nothing is bundled with the app.
 */
final class GpuDriver {
    static final class Info {
        final File dir;
        final String library, name;
        Info(File dir, String library, String name) { this.dir = dir; this.library = library; this.name = name; }
    }

    static File dir(Context c) { return new File(c.getFilesDir(), "gpu_driver"); }

    /** The installed custom driver, or null. */
    static Info installed(Context c) { return read(dir(c)); }

    private static Info read(File d) {
        File[] files = d.listFiles();
        if (files == null) return null;
        String lib = null, name = null;
        File meta = new File(d, "meta.json");
        if (meta.isFile()) {
            try (FileInputStream in = new FileInputStream(meta)) {
                byte[] b = new byte[(int) Math.min(meta.length(), 1 << 16)];
                int n = 0, r;
                while (n < b.length && (r = in.read(b, n, b.length - n)) > 0) n += r;
                JSONObject j = new JSONObject(new String(b, 0, n, StandardCharsets.UTF_8));
                lib = j.optString("libraryName", null);
                String nm = j.optString("name", ""), ver = j.optString("driverVersion", "");
                name = (nm + (ver.isEmpty() ? "" : " " + ver)).trim();
            } catch (Exception ignored) {
            }
        }
        if (lib == null || !new File(d, lib).isFile()) {
            lib = null;
            for (File f : files)
                if (f.isFile() && f.getName().endsWith(".so") && f.getName().contains("vulkan")) { lib = f.getName(); break; }
        }
        if (lib == null) return null;
        if (name == null || name.isEmpty()) name = lib;
        return new Info(d, lib, name);
    }

    private static void deleteTree(File f) {
        File[] children = f.listFiles();
        if (children != null) for (File c : children) deleteTree(c);
        f.delete();
    }

    /** Unpacks a driver package; returns the driver's name. Throws with a message for the player if it is not one. */
    static String install(Context c, Uri uri) throws Exception {
        File tmp = new File(c.getFilesDir(), "gpu_driver_new");
        deleteTree(tmp);
        if (!tmp.mkdirs()) throw new Exception("could not make the driver folder");
        long total = 0;
        try (InputStream raw = c.getContentResolver().openInputStream(uri);
             ZipInputStream zip = new ZipInputStream(raw)) {
            ZipEntry e;
            byte[] buf = new byte[1 << 16];
            while ((e = zip.getNextEntry()) != null) {
                if (e.isDirectory()) continue;
                String name = new File(e.getName()).getName(); // flat: only the file name (no folders, no "..")
                if (name.isEmpty() || name.startsWith(".")) continue;
                File out = new File(tmp, name);
                try (FileOutputStream o = new FileOutputStream(out)) {
                    int n;
                    while ((n = zip.read(buf)) > 0) {
                        total += n;
                        if (total > (256L << 20)) throw new Exception("the file is too large for a GPU driver");
                        o.write(buf, 0, n);
                    }
                }
            }
        }
        Info info = read(tmp);
        if (info == null) {
            deleteTree(tmp);
            throw new Exception("it has no Vulkan driver library (expected a .zip with meta.json and a libvulkan_*.so, e.g. a Mesa Turnip build)");
        }
        File d = dir(c);
        deleteTree(d);
        if (!tmp.renameTo(d)) throw new Exception("could not put the driver in place");
        return info.name;
    }

    /**
     * libadrenotools loads its hook libraries (lib*hook*.so) from a folder. The app's libraries stay inside the APK
     * (extractNativeLibs=false), so they are copied out once into the private folder; returns that folder (ends with
     * '/'), or null if this build has none.
     */
    static String hookDir(Context c) {
        File out = new File(c.getFilesDir(), "gpu_hooks");
        boolean any = false;
        try (java.util.zip.ZipFile apk = new java.util.zip.ZipFile(c.getApplicationInfo().sourceDir)) {
            java.util.Enumeration<? extends ZipEntry> en = apk.entries();
            byte[] buf = new byte[1 << 16];
            while (en.hasMoreElements()) {
                ZipEntry e = en.nextElement();
                String n = e.getName();
                if (!n.startsWith("lib/arm64-v8a/") || !n.endsWith(".so") || !(n.contains("hook") || n.endsWith("/libc++_shared.so"))) continue;
                any |= n.contains("hook");
                File f = new File(out, n.substring(n.lastIndexOf('/') + 1));
                if (f.isFile() && f.length() == e.getSize()) continue;
                out.mkdirs();
                try (InputStream in = apk.getInputStream(e); FileOutputStream o = new FileOutputStream(f)) {
                    int r;
                    while ((r = in.read(buf)) > 0) o.write(buf, 0, r);
                }
            }
        } catch (Exception ignored) {
            return null;
        }
        return any ? out.getAbsolutePath() + "/" : null;
    }

    /** Removes the installed custom driver. */
    static void remove(Context c) { deleteTree(dir(c)); }
}
