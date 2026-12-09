package com.fsfix.popfs;

import android.app.Activity;
import android.app.Application;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import android.system.Os;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import java.io.File;
import java.io.InputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

final class Session implements Application.ActivityLifecycleCallbacks {
    static final String DISPLAY = "com.winlator.cmod.XServerDisplayActivity";
    static final int PORT = 47611;
    static final String TAG = "PoPFS";
    private static Session instance;
    private final Application app;
    private View cover;
    private Activity display;
    private PerfOverlay perf;
    private boolean quitting;
    private boolean restarting;
    private Start starter;
    private int tries;
    private boolean up;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Runnable watchdog = new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda8
        @Override // java.lang.Runnable
        public final void run() {
            Session.this.startFailed();
        }
    };
    private final Movies movies = new Movies();

    static synchronized Session get(Application application) {
        if (instance == null) {
            Session session = new Session(application);
            instance = session;
            application.registerActivityLifecycleCallbacks(session);
            instance.listen();
        }
        return instance;
    }

    private Session(Application application) {
        this.app = application;
    }

    void launch(Start start) {
        this.starter = start;
        this.up = false;
        Intent className = new Intent().setClassName(this.app, DISPLAY);
        className.putExtra("container_id", 1);
        className.putExtra("shortcut_path", Setup.shortcutFile(this.app).getPath());
        className.addFlags(65536);
        start.startActivity(className);
        start.overridePendingTransition(0, 0);
        this.ui.removeCallbacks(this.watchdog);
        this.ui.postDelayed(this.watchdog, 30000L);
    }

    void returned(final Start start) {
        if (this.quitting || this.restarting) {
            return;
        }
        this.starter = start;
        Activity activity = this.display;
        if (activity != null && !activity.isFinishing() && !this.display.isDestroyed()) {
            Intent className = new Intent().setClassName(this.app, DISPLAY);
            className.addFlags(196608);
            try {
                start.startActivity(className);
                start.overridePendingTransition(0, 0);
                return;
            } catch (Exception e) {
            }
        }
        killChildren();
        this.restarting = true;
        this.ui.postDelayed(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda9
            @Override // java.lang.Runnable
            public final void run() {
                Session.this.m11lambda$returned$0$comfsfixpopfsSession(start);
            }
        }, 1500L);
    }

    /* JADX INFO: renamed from: lambda$returned$0$com-fsfix-popfs-Session, reason: not valid java name */
    /* synthetic */ void m11lambda$returned$0$comfsfixpopfsSession(Start start) {
        this.restarting = false;
        launch(start);
    }

    boolean running() {
        Activity activity;
        return (this.quitting || (activity = this.display) == null || activity.isFinishing() || this.display.isDestroyed()) ? false : true;
    }

    void backToGame(Activity activity) {
        Intent className = new Intent().setClassName(this.app, DISPLAY);
        className.addFlags(196608);
        try {
            activity.startActivity(className);
            activity.overridePendingTransition(0, 0);
        } catch (Exception e) {
        }
        activity.finish();
    }

    private void addCover(Activity activity, boolean z) {
        removeCover();
        try {
            ImageView imageView = new ImageView(activity);
            imageView.setBackgroundColor(-16777216);
            int iDrawable = Setup.drawable(activity, "popfs_splash");
            if (z && iDrawable != 0) {
                imageView.setImageResource(iDrawable);
                imageView.setScaleType(ImageView.ScaleType.CENTER_CROP);
            }
            imageView.setClickable(true);
            ((ViewGroup) activity.getWindow().getDecorView()).addView(imageView, new ViewGroup.LayoutParams(-1, -1));
            imageView.bringToFront();
            imageView.setElevation(1000.0f);
            this.cover = imageView;
        } catch (Exception e) {
            Log.w(TAG, "cover", e);
        }
    }

    private void removeCover() {
        View view = this.cover;
        if (view != null && (view.getParent() instanceof ViewGroup)) {
            ((ViewGroup) this.cover.getParent()).removeView(this.cover);
        }
        this.cover = null;
    }

    private void listen() {
        Thread thread = new Thread(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda7
            @Override // java.lang.Runnable
            public final void run() {
                Session.this.m9lambda$listen$0$comfsfixpopfsSession();
            }
        }, "popfs-listen");
        thread.setDaemon(true);
        thread.start();
    }

    /* JADX INFO: renamed from: lambda$listen$0$com-fsfix-popfs-Session, reason: not valid java name */
    /* synthetic */ void m9lambda$listen$0$comfsfixpopfsSession() {
        int i;
        try {
            ServerSocket serverSocket = new ServerSocket(PORT, 4, InetAddress.getByName("127.0.0.1"));
            while (true) {
                try {
                    byte[] bArr = new byte[128];
                    i = 0;
                    try (Socket socketAccept = serverSocket.accept()) {
                        socketAccept.setSoTimeout(500);
                        InputStream inputStream = socketAccept.getInputStream();
                        while (i < 128) {
                            int i2 = inputStream.read(bArr, i, 128 - i);
                            if (i2 <= 0) break;
                            i += i2;
                        }
                    } catch (SocketTimeoutException e2) {
                        // keep what was read
                    }
                    final long jUptimeMillis = SystemClock.uptimeMillis();
                    if (i > 0 && bArr[0] == 117) {
                        this.ui.post(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda4
                            @Override // java.lang.Runnable
                            public final void run() {
                                Session.this.gameUp();
                            }
                        });
                    } else if (i > 0 && bArr[0] == 113) {
                        this.ui.post(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda5
                            @Override // java.lang.Runnable
                            public final void run() {
                                Session.this.gameQuit();
                            }
                        });
                    } else if (i > 2 && bArr[0] == 109 && bArr[1] == 124) {
                        final String[] strArrSplit = new String(bArr, 0, i, StandardCharsets.US_ASCII).split("\\|");
                        if (strArrSplit.length >= 4) {
                            this.ui.post(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda6
                                @Override // java.lang.Runnable
                                public final void run() {
                                    Session.this.m10lambda$listen$1$comfsfixpopfsSession(strArrSplit, jUptimeMillis);
                                }
                            });
                        }
                    }
                } catch (Throwable th4) {
                    try {
                        serverSocket.close();
                    } catch (Throwable th5) {
                        th4.addSuppressed(th5);
                    }
                    throw th4;
                }
            }
        } catch (Exception e3) {
            Log.w(TAG, "listen", e3);
        }
    }

    /* JADX INFO: renamed from: lambda$listen$1$com-fsfix-popfs-Session, reason: not valid java name */
    /* synthetic */ void m10lambda$listen$1$comfsfixpopfsSession(String[] strArr, long j) {
        try {
            this.movies.message(this.display, strArr[1], strArr[2], Long.parseLong(strArr[3]), j);
        } catch (Exception e) {
            Log.w(TAG, "movie", e);
        }
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void gameUp() {
        Log.i(TAG, "game is drawing");
        this.up = true;
        this.tries = 0;
        this.ui.removeCallbacks(this.watchdog);
        final View view = this.cover;
        if (view != null) {
            view.animate().alpha(0.0f).setDuration(180L).withEndAction(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda1
                @Override // java.lang.Runnable
                public final void run() {
                    Session.this.m8lambda$gameUp$0$comfsfixpopfsSession(view);
                }
            });
        }
    }

    /* JADX INFO: renamed from: lambda$gameUp$0$com-fsfix-popfs-Session, reason: not valid java name */
    /* synthetic */ void m8lambda$gameUp$0$comfsfixpopfsSession(View view) {
        if (this.cover == view) {
            removeCover();
        }
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void gameQuit() {
        if (this.quitting) {
            return;
        }
        this.quitting = true;
        Log.i(TAG, "game has quit");
        this.ui.removeCallbacks(this.watchdog);
        Activity activity = this.display;
        if (activity != null) {
            addCover(activity, false);
        }
        this.ui.postDelayed(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda2
            @Override // java.lang.Runnable
            public final void run() {
                Session.this.closeAll();
            }
        }, 2500L);
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void closeAll() {
        killChildren();
        try {
            Start start = this.starter;
            if (start != null) {
                start.finishAndRemoveTask();
            }
        } catch (Exception e) {
        }
        try {
            Activity activity = this.display;
            if (activity != null) {
                activity.finishAndRemoveTask();
            }
        } catch (Exception e2) {
        }
        this.ui.postDelayed(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda0
            @Override // java.lang.Runnable
            public final void run() {
                Process.killProcess(Process.myPid());
            }
        }, 400L);
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void startFailed() {
        if (this.up || this.quitting) {
            return;
        }
        Log.w(TAG, "the game did not come up, try " + (this.tries + 1));
        int i = this.tries + 1;
        this.tries = i;
        if (i > 2) {
            this.quitting = true;
            closeAll();
            return;
        }
        killChildren();
        Activity activity = this.display;
        if (activity != null) {
            try {
                activity.finish();
            } catch (Exception e) {
            }
        }
        this.restarting = true;
        this.ui.postDelayed(new Runnable() { // from class: com.fsfix.popfs.Session$$ExternalSyntheticLambda3
            @Override // java.lang.Runnable
            public final void run() {
                Session.this.m12lambda$startFailed$0$comfsfixpopfsSession();
            }
        }, 2500L);
    }

    /* JADX INFO: renamed from: lambda$startFailed$0$com-fsfix-popfs-Session, reason: not valid java name */
    /* synthetic */ void m12lambda$startFailed$0$comfsfixpopfsSession() {
        this.restarting = false;
        Start start = this.starter;
        if (start != null) {
            launch(start);
        }
    }

    static void killChildren() {
        int iMyPid = Process.myPid();
        int iMyUid = Process.myUid();
        File[] fileArrListFiles = new File("/proc").listFiles();
        if (fileArrListFiles == null) {
            return;
        }
        for (File file : fileArrListFiles) {
            try {
                int i = Integer.parseInt(file.getName());
                if (i != iMyPid) {
                    try {
                        if (Os.stat(file.getPath()).st_uid == iMyUid && !new String(Files.readAllBytes(new File(file, "cmdline").toPath())).startsWith(app().getPackageName())) {
                            Process.killProcess(i);
                        }
                    } catch (Exception e) {
                    }
                }
            } catch (NumberFormatException e2) {
            }
        }
    }

    private static Application app() {
        return instance.app;
    }

    @Override // android.app.Application.ActivityLifecycleCallbacks
    public void onActivityCreated(Activity activity, Bundle bundle) {
    }

    @Override // android.app.Application.ActivityLifecycleCallbacks
    public void onActivityStarted(Activity activity) {
    }

    @Override // android.app.Application.ActivityLifecycleCallbacks
    public void onActivityResumed(Activity activity) {
        if (activity.getClass().getName().equals(DISPLAY)) {
            if (this.display != activity) {
                this.display = activity;
                if (!this.up) {
                    addCover(activity, true);
                }
            }
            Device.useFastestScreenMode(activity);
            if (Device.showTouchControls(activity)) TouchCamera.attachWhenReady(activity);   // smooth swipe camera over the touch controls
            if (!Device.perfOverlay(activity) || this.perf != null) {
                return;
            }
            PerfOverlay perfOverlay = new PerfOverlay();
            this.perf = perfOverlay;
            perfOverlay.attach(activity);
        }
    }

    @Override // android.app.Application.ActivityLifecycleCallbacks
    public void onActivityPaused(Activity activity) {
    }

    @Override // android.app.Application.ActivityLifecycleCallbacks
    public void onActivityStopped(Activity activity) {
    }

    @Override // android.app.Application.ActivityLifecycleCallbacks
    public void onActivitySaveInstanceState(Activity activity, Bundle bundle) {
    }

    @Override // android.app.Application.ActivityLifecycleCallbacks
    public void onActivityDestroyed(Activity activity) {
        PerfOverlay perfOverlay;
        if (activity == this.display && (perfOverlay = this.perf) != null) {
            perfOverlay.detach();
            this.perf = null;
        }
        if (activity == this.display) {
            this.display = null;
            this.cover = null;
        }
        if (activity == this.starter) {
            this.starter = null;
        }
    }
}
