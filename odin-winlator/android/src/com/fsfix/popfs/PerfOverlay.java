package com.fsfix.popfs;

import android.app.Activity;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.system.Os;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;
import java.io.File;
import java.nio.file.Files;
import java.util.HashMap;
import java.util.Map;

final class PerfOverlay {
    private static final Map<String, String> zones = new HashMap();
    private volatile boolean running;
    private Thread thread;
    private TextView view;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final int cores = Math.max(1, Runtime.getRuntime().availableProcessors());

    PerfOverlay() {
    }

    void attach(Activity activity) {
        detach();
        TextView textView = new TextView(activity);
        this.view = textView;
        textView.setTextColor(-1);
        this.view.setTextSize(2, 12.0f);
        this.view.setTypeface(Typeface.MONOSPACE);
        this.view.setBackgroundColor(-1728053248);
        int i = (int) (activity.getResources().getDisplayMetrics().density * 6.0f);
        int i2 = i / 2;
        this.view.setPadding(i, i2, i, i2);
        this.view.setElevation(998.0f);
        ((ViewGroup) activity.getWindow().getDecorView()).addView(this.view, new FrameLayout.LayoutParams(-2, -2, 8388661));
        this.running = true;
        Thread thread = new Thread(new Runnable() { // from class: com.fsfix.popfs.PerfOverlay$$ExternalSyntheticLambda1
            @Override // java.lang.Runnable
            public final void run() {
                PerfOverlay.this.loop();
            }
        }, "perf-overlay");
        this.thread = thread;
        thread.setDaemon(true);
        this.thread.start();
    }

    void detach() {
        this.running = false;
        TextView textView = this.view;
        if (textView != null && (textView.getParent() instanceof ViewGroup)) {
            ((ViewGroup) this.view.getParent()).removeView(this.view);
        }
        this.view = null;
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void loop() {
        String str;
        int i;
        long j = -1;
        long j2 = 0;
        while (this.running) {
            long jOwnTicks = ownTicks();
            long jNanoTime = System.nanoTime();
            if (j >= 0 && jNanoTime > j2) {
                str = String.format("%3.0f%%", Double.valueOf(Math.max(0.0d, ((((jOwnTicks - j) / 100.0d) / ((jNanoTime - j2) / 1.0E9d)) / ((double) this.cores)) * 100.0d)));
            } else {
                str = "--";
            }
            String strReplaceAll = read("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage").replaceAll("[^0-9]", "");
            try {
                i = (int) (Long.parseLong(read("/sys/class/kgsl/kgsl-3d0/gpuclk").trim()) / 1000000);
            } catch (Exception e) {
                i = 0;
            }
            final String str2 = "CPU " + str + "   GPU " + (strReplaceAll.isEmpty() ? "--" : strReplaceAll + "%") + (i > 0 ? " " + i + " MHz" : "") + "\nCPU " + temp("cpu-0-0-0") + "  GPU " + temp("gpuss-0") + (temp("battery").equals("--") ? "" : "  Batt " + temp("battery"));
            this.ui.post(new Runnable() { // from class: com.fsfix.popfs.PerfOverlay$$ExternalSyntheticLambda0
                @Override // java.lang.Runnable
                public final void run() {
                    PerfOverlay.this.m5lambda$loop$0$comfsfixpopfsPerfOverlay(str2);
                }
            });
            try {
                Thread.sleep(1000L);
                j = jOwnTicks;
                j2 = jNanoTime;
            } catch (InterruptedException e2) {
                return;
            }
        }
    }

    /* JADX INFO: renamed from: lambda$loop$0$com-fsfix-popfs-PerfOverlay, reason: not valid java name */
    /* synthetic */ void m5lambda$loop$0$comfsfixpopfsPerfOverlay(String str) {
        TextView textView = this.view;
        if (textView != null) {
            textView.setText(str);
        }
    }

    private static long ownTicks() {
        int iMyUid = Process.myUid();
        File[] fileArrListFiles = new File("/proc").listFiles();
        long j = 0;
        if (fileArrListFiles == null) {
            return 0L;
        }
        for (File file : fileArrListFiles) {
            char cCharAt = file.getName().charAt(0);
            if (cCharAt >= '0' && cCharAt <= '9') {
                try {
                    if (Os.stat(file.getPath()).st_uid == iMyUid) {
                        String str = new String(Files.readAllBytes(new File(file, "stat").toPath()));
                        String[] strArrSplit = str.substring(str.lastIndexOf(41) + 2).split(" ");
                        j += Long.parseLong(strArrSplit[11]) + Long.parseLong(strArrSplit[12]);
                    }
                } catch (Exception e) {
                }
            }
        }
        return j;
    }

    private static String temp(String str) {
        String str2 = zones.get(str);
        if (str2 == null) {
            File[] fileArrListFiles = new File("/sys/class/thermal").listFiles();
            if (fileArrListFiles != null) {
                for (File file : fileArrListFiles) {
                    if (read(file.getPath() + "/type").trim().equals(str)) {
                        str2 = file.getPath() + "/temp";
                        break;
                    }
                }
            }
            zones.put(str, str2 == null ? "" : str2);
        }
        if (str2 == null || str2.isEmpty()) {
            return "--";
        }
        try {
            return Math.round(Long.parseLong(read(str2).trim()) / 1000.0d) + "°C";
        } catch (Exception e) {
            return "--";
        }
    }

    private static String read(String str) {
        try {
            return new String(Files.readAllBytes(new File(str).toPath()));
        } catch (Exception e) {
            return "";
        }
    }
}
