package com.fsfix.popfs;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.AssetFileDescriptor;
import android.graphics.Point;
import android.os.Handler;
import android.os.Looper;
import android.preference.PreferenceManager;
import android.view.Display;
import android.view.InputDevice;
import android.view.WindowManager;
import com.winlator.cmod.container.Container;
import com.winlator.cmod.container.ContainerManager;
import com.winlator.cmod.contents.ContentsManager;
import com.winlator.cmod.core.Callback;
import com.winlator.cmod.core.FileUtils;
import com.winlator.cmod.core.OnExtractFileListener;
import com.winlator.cmod.core.TarCompressorUtils;
import com.winlator.cmod.inputcontrols.ControllerManager;
import com.winlator.cmod.xenvironment.ImageFs;
import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Iterator;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicLong;
import org.json.JSONObject;

final class Setup {
    static final int ENV_VERSION = 2;
    static final int SYSTEM_VERSION = 24;
    static final String WINE = "proton-9.0-x86_64";

    interface Progress {
        void at(String str, int i);
    }

    Setup() {
    }

    static int drawable(Context context, String str) {
        int identifier = context.getResources().getIdentifier(str, "drawable", "com.winlator.cmod");
        return identifier != 0 ? identifier : context.getResources().getIdentifier(str, "drawable", context.getPackageName());
    }

    static File gameDir(Context context) {
        return new File(context.getDataDir(), "storage/pop");
    }

    static File containerDir(Context context) {
        return new File(ImageFs.find(context).getRootDir(), "home/xuser-1");
    }

    static File shortcutFile(Context context) {
        return new File(containerDir(context), ".wine/drive_c/users/xuser/Desktop/Prince of Persia The Forgotten Sands.desktop");
    }

    static boolean systemReady(Context context) {
        ImageFs imageFsFind = ImageFs.find(context);
        return imageFsFind.isValid() && imageFsFind.getVersion() >= SYSTEM_VERSION && new File(imageFsFind.getRootDir(), "opt/proton-9.0-x86_64/bin").isDirectory();
    }

    static boolean installSystem(Context context, final Progress progress) {
        ImageFs imageFsFind = ImageFs.find(context);
        File rootDir = imageFsFind.getRootDir();
        if (rootDir.isDirectory()) {
            File[] fileArrListFiles = rootDir.listFiles();
            if (fileArrListFiles != null) {
                for (File file : fileArrListFiles) {
                    if (!file.isDirectory() || !file.getName().equals("home")) {
                        FileUtils.delete(file);
                    }
                }
            }
        } else {
            rootDir.mkdirs();
        }
        final long size = (long) (FileUtils.getSize(context, "imagefs.txz") * 4.1666665f);
        final AtomicLong atomicLong = new AtomicLong();
        if (!TarCompressorUtils.extract(TarCompressorUtils.Type.XZ, context, "imagefs.txz", rootDir, new OnExtractFileListener() { // from class: com.fsfix.popfs.Setup$$ExternalSyntheticLambda1
            public final File onExtractFile(File file2, long j) {
                return Setup.lambda$installSystem$0(progress, atomicLong, size, file2, j);
            }
        })) {
            return false;
        }
        progress.at("Preparing (first start only)", 92);
        File file2 = new File(rootDir, "opt/proton-9.0-x86_64");
        file2.mkdirs();
        if (!TarCompressorUtils.extract(TarCompressorUtils.Type.XZ, context, "proton-9.0-x86_64.txz", file2)) {
            return false;
        }
        imageFsFind.createImgVersionFile(SYSTEM_VERSION);
        progress.at("Preparing (first start only)", 100);
        return true;
    }

    static /* synthetic */ File lambda$installSystem$0(Progress progress, AtomicLong atomicLong, long j, File file, long j2) {
        if (j2 > 0) {
            progress.at("Preparing (first start only)", (int) Math.min(90L, (atomicLong.addAndGet(j2) * 90) / Math.max(1L, j)));
        }
        return file;
    }

    static boolean containerReady(Context context) {
        return new File(containerDir(context), ".container").isFile() && shortcutFile(context).isFile() && new File(containerDir(context), ".popfs_env_2").isFile();
    }

    static int[] gameSize(Context context) {
        int iMin;
        int i;
        Display defaultDisplay = ((WindowManager) context.getSystemService("window")).getDefaultDisplay();
        Point point = new Point();
        defaultDisplay.getRealSize(point);
        int iMax = Math.max(point.x, point.y);
        int iMin2 = Math.min(point.x, point.y);
        int i2 = iMax * 9;
        int i3 = iMin2 * 16;
        if (Math.abs(i2 - i3) * 100 <= i3 * 3 || i2 > i3) {
            iMin = Math.min(iMin2, 1080);
            i = (iMin * 16) / 9;
        } else {
            iMin = Math.min(iMin2, 1080);
            i = (iMax * iMin) / iMin2;
        }
        return new int[]{i & (-2), iMin & (-2)};
    }

    static String asset(Context context, String str) throws Exception {
        InputStream inputStreamOpen = context.getAssets().open("popfs/" + str);
        try {
            ByteArrayOutputStream byteArrayOutputStream = new ByteArrayOutputStream();
            byte[] bArr = new byte[8192];
            while (true) {
                int i = inputStreamOpen.read(bArr);
                if (i <= 0) {
                    break;
                }
                byteArrayOutputStream.write(bArr, 0, i);
            }
            String str2 = new String(byteArrayOutputStream.toByteArray(), StandardCharsets.UTF_8);
            if (inputStreamOpen != null) {
                inputStreamOpen.close();
            }
            return str2;
        } catch (Throwable th) {
            if (inputStreamOpen != null) {
                try {
                    inputStreamOpen.close();
                } catch (Throwable th2) {
                    th.addSuppressed(th2);
                }
            }
            throw th;
        }
    }

    static JSONObject containerData(Context context) throws Exception {
        String string;
        String string2;
        JSONObject jSONObject = new JSONObject(asset(context, "container.json"));
        int[] iArrGameSize = gameSize(context);
        boolean z = true;
        int iMax = Math.max(1, Runtime.getRuntime().availableProcessors());
        StringBuilder sb = new StringBuilder();
        int i = 0;
        while (i < iMax) {
            sb.append(i == 0 ? "" : ",").append(i);
            i++;
        }
        jSONObject.put("name", "Prince of Persia");
        jSONObject.put("screenSize", iArrGameSize[0] + "x" + iArrGameSize[1]);
        jSONObject.put("cpuList", sb.toString());
        jSONObject.put("drives", "D:" + context.getDataDir().getPath() + "/storageE:/data/data/" + context.getPackageName() + "/storage");
        jSONObject.put("wineVersion", WINE);
        jSONObject.put("extraData", new JSONObject());
        Device.apply(context, jSONObject);
        if (!Device.showFps(context) && !Device.perfOverlay(context)) {
            z = false;
        }
        jSONObject.put("showFPS", z);
        File externalFilesDir = context.getExternalFilesDir(null);
        File file = externalFilesDir == null ? null : new File(externalFilesDir, "env.txt");
        string2 = null;
        try { if (file != null && file.isFile() && file.canRead()) string2 = FileUtils.readString(file); } catch (Exception e) { string2 = null; }   // unreadable test file: ignore
        if (string2 != null && !string2.trim().isEmpty()) {
            jSONObject.put("envVars", jSONObject.getString("envVars") + " " + string2.trim());
        }
        File file2 = externalFilesDir != null ? new File(externalFilesDir, "container.json") : null;
        string = null;
        try { if (file2 != null && file2.isFile() && file2.canRead()) string = FileUtils.readString(file2); } catch (Exception e) { string = null; }
        if (string != null) {
            JSONObject jSONObject2 = new JSONObject(string);
            Iterator<String> itKeys = jSONObject2.keys();
            while (itKeys.hasNext()) {
                String next = itKeys.next();
                jSONObject.put(next, jSONObject2.get(next));
            }
        }
        return jSONObject;
    }

    static boolean createContainer(final Context context) throws Exception {
        installDriver(context);
        File fileContainerDir = containerDir(context);
        if (!new File(fileContainerDir, ".container").isFile()) {
            FileUtils.delete(fileContainerDir);
            final JSONObject jSONObjectContainerData = containerData(context);
            final CountDownLatch countDownLatch = new CountDownLatch(1);
            final Container[] containerArr = new Container[1];
            new Handler(Looper.getMainLooper()).post(new Runnable() { // from class: com.fsfix.popfs.Setup$$ExternalSyntheticLambda0
                @Override // java.lang.Runnable
                public final void run() {
                    Context context2 = context;
                    new ContainerManager(context2).createContainerAsync(jSONObjectContainerData, new ContentsManager(context2), new Callback() { // from class: com.fsfix.popfs.Setup$$ExternalSyntheticLambda2
                        public final void call(Object obj) {
                            Setup.lambda$createContainer$1(containerArr, countDownLatch, (Container) obj);
                        }
                    });
                }
            });
            countDownLatch.await();
            if (containerArr[0] == null || !new File(fileContainerDir, ".container").isFile()) {
                return false;
            }
            File file = new File(fileContainerDir, ".container");
            JSONObject jSONObject = new JSONObject(FileUtils.readString(file));
            jSONObject.put("envVars", jSONObjectContainerData.getString("envVars"));
            FileUtils.writeString(file, jSONObject.toString());
            int[] iArrGameSize = gameSize(context);
            String strReplaceAll = asset(context, "registry.txt").replaceAll("\"ScreenResolutionWidth\"=dword:[0-9a-f]{8}", String.format("\"ScreenResolutionWidth\"=dword:%08x", Integer.valueOf(iArrGameSize[0]))).replaceAll("\"ScreenResolutionHeight\"=dword:[0-9a-f]{8}", String.format("\"ScreenResolutionHeight\"=dword:%08x", Integer.valueOf(iArrGameSize[1])));
            File file2 = new File(fileContainerDir, ".wine/user.reg");
            String string = FileUtils.readString(file2);
            if (string == null) {
                return false;
            }
            if (!string.contains("The Forgotten Sands")) {
                FileUtils.writeString(file2, string + (string.endsWith("\n") ? "" : "\n") + strReplaceAll);
            }
        } else {
            File file3 = new File(fileContainerDir, ".container");
            JSONObject jSONObject2 = new JSONObject(FileUtils.readString(file3));
            JSONObject jSONObjectContainerData2 = containerData(context);
            jSONObjectContainerData2.put("id", jSONObject2.optInt("id", 1));
            if (jSONObject2.has("extraData")) {
                jSONObjectContainerData2.put("extraData", jSONObject2.get("extraData"));
            }
            FileUtils.writeString(file3, jSONObjectContainerData2.toString());
        }
        File fileShortcutFile = shortcutFile(context);
        fileShortcutFile.getParentFile().mkdirs();
        String sc = asset(context, "shortcut.desktop").replace("@PKG@", context.getPackageName());
        if (Device.showTouchControls(context)) sc = sc.replaceFirst("\\[Extra Data\\]\\r?\\n", "[Extra Data]\ncontrolsProfile=3\n");   // Winlator's "Virtual Gamepad"
        FileUtils.writeString(fileShortcutFile, sc);
        new File(fileContainerDir, ".popfs_env_2").createNewFile();
        return true;
    }

    static /* synthetic */ void lambda$createContainer$1(Container[] containerArr, CountDownLatch countDownLatch, Container container) {
        containerArr[0] = container;
        countDownLatch.countDown();
    }

    static String assignController(Context context) {
        String deviceIdentifier;
        SharedPreferences defaultSharedPreferences = PreferenceManager.getDefaultSharedPreferences(context);
        String string = defaultSharedPreferences.getString("controller_slot_0", null);
        int[] deviceIds = InputDevice.getDeviceIds();
        int length = deviceIds.length;
        int i = -1;
        int i2 = 0;
        String str = null;
        String name = null;
        String name2 = null;
        int i3 = -1;
        int i4 = 0;
        while (true) {
            if (i4 >= length) {
                break;
            }
            InputDevice device = InputDevice.getDevice(deviceIds[i4]);
            if (device != null && !device.isVirtual() && ControllerManager.isGameController(device) && (deviceIdentifier = ControllerManager.getDeviceIdentifier(device)) != null) {
                int i5 = (device.getMotionRange(i2, 16777232) != null && device.getMotionRange(11, 16777232) != null ? 10 : 0) + ((device.getSources() & 1025) == 1025 ? 2 : 0);
                if (deviceIdentifier.equals(string)) {
                    name2 = device.getName();
                    i = i5;
                }
                if (i5 > i3) {
                    name = device.getName();
                    i3 = i5;
                    str = deviceIdentifier;
                }
            }
            i4++;
            i2 = 0;
        }
        if (i >= 10 || (i >= 0 && i >= i3)) {
            return name2;
        }
        if (str == null) {
            return null;
        }
        defaultSharedPreferences.edit().putString("controller_slot_0", str).putBoolean("enabled_slot_0", true).commit();
        return name;
    }

    /* JADX WARN: Code duplicated, block: B:102:0x0107 A[EDGE_INSN: B:102:0x0107->B:55:0x0107 BREAK  A[LOOP:2: B:51:0x00fd->B:103:?], SYNTHETIC] */
    /* JADX WARN: Code duplicated, block: B:47:0x00c3  */
    /* JADX WARN: Code duplicated, block: B:53:0x0103 A[Catch: all -> 0x0135, TRY_LEAVE, TryCatch #0 {all -> 0x0135, blocks: (B:50:0x00fb, B:51:0x00fd, B:53:0x0103), top: B:77:0x00fb, outer: #6 }] */
    /* JADX WARN: Code duplicated, block: B:57:0x010c  */
    /* JADX WARN: Code duplicated, block: B:79:0x0142 A[EXC_TOP_SPLITTER, SYNTHETIC] */
    /* JADX WARN: Code duplicated, block: B:98:0x011c A[SYNTHETIC] */
    /* JADX WARN: Code duplicated, block: B:99:0x0118 A[SYNTHETIC] */
    static void installDriver(Context c) throws Exception {
        String drv = Device.bundledDriver(c);
        if (drv == null) return;
        File dir = new File(c.getFilesDir(), "imagefs/contents/adrenotools/" + drv);
        File[] others = dir.getParentFile().listFiles();                 // drivers of earlier app versions
        if (others != null) for (File o : others) if (o.isDirectory() && !o.getName().equals(drv) && !o.getName().equals("temp")) FileUtils.delete(o);
        String[] files = c.getAssets().list("popfs/driver");
        if (files == null) return;
        dir.mkdirs();
        for (String name : files) {
            File dst = new File(dir, name);
            long want;
            try (android.content.res.AssetFileDescriptor fd = c.getAssets().openFd("popfs/driver/" + name)) { want = fd.getLength(); }
            catch (Exception e) { want = -1; }                      // stored compressed: size not known this way
            if (dst.isFile() && (want < 0 ? dst.length() > 0 : dst.length() == want)) continue;
            File tmp = new File(dir, name + ".new");
            try (InputStream in = c.getAssets().open("popfs/driver/" + name); OutputStream o = new FileOutputStream(tmp)) {
                byte[] b = new byte[1 << 16]; int n;
                while ((n = in.read(b)) > 0) o.write(b, 0, n);
            }
            dst.delete();
            if (!tmp.renameTo(dst)) throw new java.io.IOException("could not place " + name);
        }
    }

    static void applyMemoryOrder(Context context) throws Exception {
        File file = new File(containerDir(context), ".container");
        if (file.isFile()) {
            JSONObject jSONObject = new JSONObject(FileUtils.readString(file));
            String str = jSONObject.optString("envVars", "").replaceAll("(^| )BOX64_DYNAREC_STRONGMEM=[^ ]*", "").replaceAll("(^| )DXVK_HUD=[^ ]*", "").trim() + " DXVK_HUD=0";
            if (!str.equals(jSONObject.optString("envVars", ""))) {
                jSONObject.put("envVars", str);
                FileUtils.writeString(file, jSONObject.toString());
            }
        }
    }

    static void applyQuality(Context context) {
        String strReplaceAll;
        String string;
        String[] strArr;
        int i;
        int iQuality = Device.quality(context);
        int[] iArr = {50, 75, 100};
        int[] iArr2 = {4, 4, 5};
        int[] iArr3 = {4, 5, 8};
        char c = 1;
        int[] iArr4 = {1, 0, 0};
        File file = new File(containerDir(context), ".wine/user.reg");
        String string2 = FileUtils.readString(file);
        if (string2 == null || !string2.contains("The Forgotten Sands")) {
            return;
        }
        String[][] strArr2 = {new String[]{"Shadows", String.valueOf(iQuality)}, new String[]{"PostEffects", String.valueOf(Math.min(iQuality, 1))}, new String[]{"ParticleEffectNumber", String.valueOf(iArr[iQuality])}, new String[]{"PhysicsSolverIters", String.valueOf(iArr2[iQuality])}, new String[]{"PhysicsSolverClamp", String.valueOf(iArr3[iQuality])}, new String[]{"RagdollNoCollisions", String.valueOf(iArr4[iQuality])}, new String[]{"VisualQualityLvl", String.valueOf(iQuality)}, new String[]{"DefaultSetting", "0"}};
        File externalFilesDir = context.getExternalFilesDir(null);
        File file2 = externalFilesDir != null ? new File(externalFilesDir, "quality.txt") : null;
        if (file2 == null || !file2.isFile() || (string = FileUtils.readString(file2)) == null) {
            strReplaceAll = string2;
        } else {
            String[] strArrSplit = string.split("[ \t\r\n]+");
            int length = strArrSplit.length;
            int i2 = 0;
            strReplaceAll = string2;
            while (i2 < length) {
                String[] strArrSplit2 = strArrSplit[i2].split("=", 2);
                if (strArrSplit2.length == 2 && strArrSplit2[c].matches("[0-9]+")) {
                    int i3 = 0;
                    boolean z = false;
                    while (i3 < 8) {
                        String[] strArr3 = strArr2[i3];
                        String[] strArr4 = strArrSplit;
                        int i4 = length;
                        if (strArr3[0].equals(strArrSplit2[0])) {
                            strArr3[1] = strArrSplit2[1];
                            z = true;
                        }
                        i3++;
                        strArrSplit = strArr4;
                        length = i4;
                    }
                    strArr = strArrSplit;
                    i = length;
                    if (!z) {
                        strReplaceAll = strReplaceAll.replaceAll("(?m)^\"" + strArrSplit2[0] + "\"=dword:[0-9a-fA-F]{8}", "\"" + strArrSplit2[0] + "\"=" + String.format("dword:%08x", Integer.valueOf(Integer.parseInt(strArrSplit2[1]))));
                    }
                } else {
                    strArr = strArrSplit;
                    i = length;
                }
                i2++;
                strArrSplit = strArr;
                length = i;
                c = 1;
            }
        }
        for (int i5 = 0; i5 < 8; i5++) {
            String[] strArr5 = strArr2[i5];
            strReplaceAll = strReplaceAll.replaceAll("(?m)^\"" + strArr5[0] + "\"=dword:[0-9a-fA-F]{8}", "\"" + strArr5[0] + "\"=" + String.format("dword:%08x", Integer.valueOf(Integer.parseInt(strArr5[1]))));
        }
        if (!strReplaceAll.equals(string2)) {
            FileUtils.writeString(file, strReplaceAll);
        }
    }

    static File saveDir(Context context) {
        return new File(containerDir(context), ".wine/drive_c/users/xuser/AppData/Local/storage/SKIDROW/11");
    }

    static int importSaves(Context context) {
        File externalFilesDir = context.getExternalFilesDir(null);
        File[] fileArrListFiles = externalFilesDir != null ? new File(externalFilesDir, "save").listFiles() : null;
        if (fileArrListFiles == null || fileArrListFiles.length == 0) {
            return 0;
        }
        File fileSaveDir = saveDir(context);
        fileSaveDir.mkdirs();
        int i = 0;
        for (File file : fileArrListFiles) {
            if (file.isFile()) {
                try {
                    try (FileInputStream fileInputStream = new FileInputStream(file); FileOutputStream fileOutputStream = new FileOutputStream(new File(fileSaveDir, file.getName()))) {
                        byte[] bArr = new byte[65536];
                        int n;
                        while ((n = fileInputStream.read(bArr)) > 0) fileOutputStream.write(bArr, 0, n);
                    }
                    i++;
                    file.delete();
                } catch (Exception e) {
                }
            }
        }
        return i;
    }

    /* JADX WARN: Bottom block not found for handler: all -> 0x0244 */
    /* JADX WARN: Code duplicated, block: B:107:0x0127 A[EXC_TOP_SPLITTER, SYNTHETIC] */
    /* JADX WARN: Code duplicated, block: B:125:? A[SYNTHETIC] */
    /*
        Code decompiled incorrectly, please refer to instructions dump.
    */
    static void syncFix(Context context) throws Exception {
        int iFrameCap = Device.frameCap(context);
        String strButtons = Device.buttons(context);
        boolean zEquals = strButtons.equals("odin");
        int i = strButtons.equals("ps") ? 1 : 2;
        int skipLogos = 1;   // logos play everywhere, skippable with a button (SkipLogos=2 = skipped by themselves, unused)
        String str = asset(context, "fix_version.txt").trim() + "-" + iFrameCap + "-0-" + strButtons + "p-L" + skipLogos;
        File file = new File(gameDir(context), ".fix_version");
        String string = file.isFile() ? FileUtils.readString(file) : null;
        if (string != null && string.trim().equals(str) && new File(gameDir(context), "xinput1_3.dll").isFile()) {
            return;
        }
        String[] strArr = {"xinput1_3.dll", "fsfix.ini"};
        for (String str2 : strArr) {
            File file2 = new File(gameDir(context), str2 + ".new");
            try (InputStream in = context.getAssets().open("popfs/" + str2); FileOutputStream out = new FileOutputStream(file2)) {
                byte[] bArr = new byte[65536];
                int n;
                while ((n = in.read(bArr)) > 0) out.write(bArr, 0, n);
            }
            File file3 = new File(gameDir(context), str2);
            file3.delete();
            if (!file2.renameTo(file3)) throw new IOException("could not place " + str2);
        }
        File file4 = new File(gameDir(context), "fsfix.ini");
        String string2 = FileUtils.readString(file4);
        if (string2 != null) {
            String ini = string2.replaceAll("(?m)^FrameRateCap=\\d+", "FrameRateCap=" + iFrameCap).replaceAll("FaceButtonsByPosition=\\d+", "FaceButtonsByPosition=0").replaceAll("(?m)^RenderHeight=\\d+", "RenderHeight=" + (Device.renderHeight(context) != 900 ? 0 : 900)).replaceAll("(?m)^ButtonIcons=\\d+", "ButtonIcons=" + i).replaceAll("(?m)^MenuFrameRateCap=\\d+", "MenuFrameRateCap=" + (Device.canDo120(context) ? 120 : 0)).replaceAll("(?m)^SkipLogos=\\d+", "SkipLogos=" + skipLogos);
            // Odin button pictures: the fix swaps the game's own A/B and X/Y icons at run time (nothing shipped)
            if (ini.matches("(?s).*(?m:^OdinButtons=\\d+).*")) ini = ini.replaceAll("(?m)^OdinButtons=\\d+", "OdinButtons=" + (zEquals ? 1 : 0));
            else ini = ini.replaceFirst("\\[FSFix\\]", "[FSFix]\nOdinButtons=" + (zEquals ? 1 : 0));
            FileUtils.writeString(file4, ini);
        }
        // Odin icon files shipped by versions up to 1.0.58 (game pictures): no longer used
        for (String old : new String[]{"0b395b0502b54d6f", "0dd9bf425cb43c1e", "42a5dcddb26888aa", "b528790c3ece8b37"}) new File(new File(gameDir(context), "Textures"), old + ".dds").delete();
        FileUtils.writeString(file, str);
    }

    static boolean gameReady(Context context) {
        return new File(gameDir(context), ".pak_ok").isFile() && new File(gameDir(context), "Prince of Persia.exe").isFile();
    }

    // ---------------------------------------------------------------- import from the player's own PC game folder
    static final String EXE = "Prince of Persia.exe";

    private static final class Doc {
        final String id, name, mime; final long size;
        Doc(String id, String name, String mime, long size) { this.id = id; this.name = name; this.mime = mime; this.size = size; }
        boolean dir() { return android.provider.DocumentsContract.Document.MIME_TYPE_DIR.equals(mime); }
    }

    private static java.util.List<Doc> children(Context c, android.net.Uri tree, String docId) {
        java.util.List<Doc> out = new java.util.ArrayList<>();
        android.net.Uri u = android.provider.DocumentsContract.buildChildDocumentsUriUsingTree(tree, docId);
        String[] cols = {android.provider.DocumentsContract.Document.COLUMN_DOCUMENT_ID, android.provider.DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                android.provider.DocumentsContract.Document.COLUMN_MIME_TYPE, android.provider.DocumentsContract.Document.COLUMN_SIZE};
        try (android.database.Cursor cur = c.getContentResolver().query(u, cols, null, null, null)) {
            if (cur != null) while (cur.moveToNext()) out.add(new Doc(cur.getString(0), cur.getString(1), cur.getString(2), cur.isNull(3) ? 0 : cur.getLong(3)));
        }
        return out;
    }

    /** The folder that holds Prince of Persia.exe: the chosen folder or one/two levels below it. */
    private static String findGameRoot(Context c, android.net.Uri tree, String docId, int depth) {
        java.util.List<Doc> kids = children(c, tree, docId);
        for (Doc d : kids) if (!d.dir() && d.name != null && d.name.equalsIgnoreCase(EXE)) return docId;
        if (depth <= 0) return null;
        for (Doc d : kids) if (d.dir()) { String r = findGameRoot(c, tree, d.id, depth - 1); if (r != null) return r; }
        return null;
    }

    private static long collect(Context c, android.net.Uri tree, String docId, String rel, java.util.List<String[]> files) {
        long total = 0;
        for (Doc d : children(c, tree, docId)) {
            if (d.name == null || d.name.contains("/") || d.name.equals("..") || d.name.equals(".")) continue;
            String r = rel.isEmpty() ? d.name : rel + "/" + d.name;
            if (d.dir()) total += collect(c, tree, d.id, r, files);
            else { files.add(new String[]{d.id, r, Long.toString(d.size)}); total += d.size; }
        }
        return total;
    }

    /**
     * Copies the player's own PC game folder (any copy of the PC release that has Prince of Persia.exe in its main
     * folder) into the app. Returns null when it worked, otherwise what went wrong.
     */
    static String importFolder(Context c, android.net.Uri tree, Progress p) throws Exception {
        p.at("Looking for the game", -1);
        String treeId = android.provider.DocumentsContract.getTreeDocumentId(tree);
        String root = findGameRoot(c, tree, treeId, 2);
        if (root == null) return "\"" + EXE + "\" was not found in that folder. Choose the game's main folder.";
        java.util.List<String[]> files = new java.util.ArrayList<>();
        long total = collect(c, tree, root, "", files);
        File dir = gameDir(c);
        long need = total + (300L << 20);
        for (String[] f : files) { File old = new File(dir, f[1].equalsIgnoreCase(EXE) ? EXE : f[1]); if (old.isFile()) need -= old.length(); }   // replaced in place
        if (c.getDataDir().getUsableSpace() < need) return "Not enough free space (about " + (need / 1000000000L + 1) + " GB more needed).";
        dir.mkdirs();
        new File(dir, ".pak_ok").delete();
        new File(dir, ".fix_version").delete();             // put our fix files back over any copied ones
        byte[] buf = new byte[1 << 20]; long done = 0;
        for (String[] f : files) {
            String rel = f[1];
            if (rel.equalsIgnoreCase(EXE)) rel = EXE;
            File out = new File(dir, rel);
            File parent = out.getParentFile(); if (parent != null) parent.mkdirs();
            android.net.Uri u = android.provider.DocumentsContract.buildDocumentUriUsingTree(tree, f[0]);
            try (InputStream in = c.getContentResolver().openInputStream(u); OutputStream o = new BufferedOutputStream(new FileOutputStream(out), 1 << 20)) {
                if (in == null) return "Could not read " + rel;
                int n;
                while ((n = in.read(buf)) > 0) {
                    o.write(buf, 0, n); done += n;
                    if (total > 0) p.at("Copying the game files", (int) (done * 100 / total));
                }
            }
        }
        if (!new File(dir, EXE).isFile()) return "\"" + EXE + "\" could not be copied.";
        new File(dir, ".pak_ok").createNewFile();
        return null;
    }

    /** Unpacks a PoPTFS.pak: "POPTFS1\u0000", uint32 count, then per file uint16 name length, name, uint64 size, bytes; "END!". */
    static String importPak(Context context, InputStream raw, long totalBytes, Progress progress) {
        File dir = gameDir(context);
        try (DataInputStream in = new DataInputStream(new BufferedInputStream(raw, 1 << 20))) {
            byte[] magic = new byte[8]; in.readFully(magic);
            if (!new String(magic, StandardCharsets.US_ASCII).equals("POPTFS1\u0000")) return "This is not a PoPTFS.pak file.";
            int count = Integer.reverseBytes(in.readInt());
            if (count <= 0 || count > 100000) return "The pak file is damaged.";
            long need = (totalBytes > 0 ? totalBytes : 6500000000L) + 314572800L;
            if (context.getDataDir().getUsableSpace() < need) return "Not enough free space (about " + (need / 1000000000L) + " GB needed).";
            dir.mkdirs();
            boolean game = false;
            byte[] buf = new byte[1 << 20]; long done = 0;
            for (int i = 0; i < count; i++) {
                int nl = Short.reverseBytes(in.readShort()) & 0xFFFF;
                byte[] nb = new byte[nl]; in.readFully(nb);
                String name = new String(nb, StandardCharsets.UTF_8);
                long size = Long.reverseBytes(in.readLong());
                if (name.contains("..") || name.startsWith("/") || name.contains("\\") || size < 0) return "The pak file is damaged.";
                if (name.equals("Prince of Persia.exe")) { new File(dir, ".pak_ok").delete(); game = true; }
                File out = new File(dir, name);
                File parent = out.getParentFile(); if (parent != null) parent.mkdirs();
                try (OutputStream o = new BufferedOutputStream(new FileOutputStream(out), 1 << 20)) {
                    long left = size;
                    while (left > 0) {
                        int n = in.read(buf, 0, (int) Math.min(buf.length, left));
                        if (n < 0) return "The pak file is incomplete.";
                        o.write(buf, 0, n); left -= n; done += n;
                        if (totalBytes > 0) progress.at("Importing", (int) (done * 100 / totalBytes));
                    }
                }
            }
            byte[] end = new byte[4]; in.readFully(end);
            if (!new String(end, StandardCharsets.US_ASCII).equals("END!")) return "The pak file is incomplete.";
            if (game) new File(dir, ".pak_ok").createNewFile();
            return null;
        } catch (Exception e) {
            return "Import failed: " + e.getMessage();
        }
    }
}
