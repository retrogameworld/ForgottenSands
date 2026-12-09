package com.fsfix.popfs;

import android.R;
import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.KeyEvent;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;

public class Start extends Activity {
    private static final int PICK = 7;
    private static final int PICK_DIR = 8;
    private Button pickDir;
    private static final String[] QUALITY = {"Low", "Medium", "High"};
    private ProgressBar bar;
    private TextView hint;
    private boolean launched;
    private boolean leftAfterLaunch;
    private TextView mFps;
    private TextView mPlay;
    private TextView mQuality;
    private TextView mGpu;
    private LinearLayout menu;
    private Button pick;
    private boolean restored;
    private TextView status;
    private boolean working;

    @Override // android.app.Activity
    protected void onCreate(Bundle bundle) {
        super.onCreate(bundle);
        getWindow().addFlags(1152);
        if (Build.VERSION.SDK_INT >= 28) {
            getWindow().getAttributes().layoutInDisplayCutoutMode = 1;
        }
        FrameLayout frameLayout = new FrameLayout(this);
        frameLayout.setBackgroundColor(-16777216);
        ImageView imageView = new ImageView(this);
        int iDrawable = Setup.drawable(this, "popfs_splash");
        if (iDrawable != 0) {
            imageView.setImageResource(iDrawable);
            imageView.setScaleType(ImageView.ScaleType.CENTER_CROP);
        }
        frameLayout.addView(imageView, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout linearLayout = new LinearLayout(this);
        linearLayout.setOrientation(1);
        linearLayout.setGravity(1);
        TextView textView = new TextView(this);
        this.status = textView;
        textView.setTextColor(-1511690);
        this.status.setTextSize(2, 16.0f);
        this.status.setShadowLayer(6.0f, 0.0f, 1.0f, -1073741824);
        this.status.setGravity(17);
        ProgressBar progressBar = new ProgressBar(this, null, R.attr.progressBarStyleHorizontal);
        this.bar = progressBar;
        progressBar.setMax(100);
        this.bar.setVisibility(8);
        Button button = new Button(this);
        this.pick = button;
        button.setText("Choose PoPTFS.pak");
        this.pick.setVisibility(8);
        this.pick.setOnClickListener(new View.OnClickListener() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda4
            @Override // android.view.View.OnClickListener
            public final void onClick(View view) {
                Start.this.m21lambda$onCreate$0$comfsfixpopfsStart(view);
            }
        });
        this.pickDir = new Button(this);
        this.pickDir.setText("Choose game folder");
        this.pickDir.setVisibility(8);
        this.pickDir.setOnClickListener(v -> chooseFolder());
        TextView textView2 = new TextView(this);
        this.hint = textView2;
        textView2.setTextColor(-3615516);
        this.hint.setTextSize(2, 13.0f);
        this.hint.setShadowLayer(6.0f, 0.0f, 1.0f, -1073741824);
        this.hint.setGravity(17);
        this.hint.setVisibility(8);
        int i = (int) (getResources().getDisplayMetrics().density * 10.0f);
        linearLayout.addView(this.status, new LinearLayout.LayoutParams(-2, -2));
        LinearLayout.LayoutParams layoutParams = new LinearLayout.LayoutParams((int) (getResources().getDisplayMetrics().density * 360.0f), -2);
        layoutParams.topMargin = i;
        linearLayout.addView(this.bar, layoutParams);
        LinearLayout.LayoutParams layoutParams2 = new LinearLayout.LayoutParams(-2, -2);
        layoutParams2.topMargin = i;
        LinearLayout pickRow = new LinearLayout(this);
        pickRow.setOrientation(LinearLayout.HORIZONTAL);
        pickRow.setGravity(17);
        pickRow.addView(this.pickDir, new LinearLayout.LayoutParams(-2, -2));
        LinearLayout.LayoutParams pakLp = new LinearLayout.LayoutParams(-2, -2);
        pakLp.leftMargin = i;
        pickRow.addView(this.pick, pakLp);
        linearLayout.addView(pickRow, layoutParams2);
        LinearLayout.LayoutParams layoutParams3 = new LinearLayout.LayoutParams(-2, -2);
        layoutParams3.topMargin = i;
        linearLayout.addView(this.hint, layoutParams3);
        FrameLayout.LayoutParams layoutParams4 = new FrameLayout.LayoutParams(-1, -2, 80);
        layoutParams4.bottomMargin = (int) (getResources().getDisplayMetrics().density * 56.0f);
        frameLayout.addView(linearLayout, layoutParams4);
        setContentView(frameLayout);
        hideBars();
        iconMenu(getIntent());
        boolean z = bundle != null && bundle.getBoolean("launched");
        this.launched = z;
        this.restored = z;
        if (!z && Session.get(getApplication()).running()) {
            Session.get(getApplication()).backToGame(this);
        } else if (!this.launched) {
            go();
        }
    }

    /* JADX INFO: renamed from: lambda$onCreate$0$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m21lambda$onCreate$0$comfsfixpopfsStart(View view) {
        choosePak();
    }

    private void iconMenu(Intent intent) {
        int i;
        String str;
        if (intent == null) {
            return;
        }
        String str2 = Session.get(getApplication()).running() ? " from the next start" : "";
        if (intent.hasExtra("fps") || intent.hasExtra("perf")) {
            if (Device.perfOverlay(this)) {
                i = 2;
            } else {
                i = Device.showFps(this) ? 1 : 0;
            }
            int i2 = (i + 1) % 3;
            Device.setShowFps(this, i2 == 1);
            Device.setPerfOverlay(this, i2 == 2);
            Toast.makeText(this, new String[]{"Overlay off", "FPS counter on", "FPS + CPU/GPU/temperatures on"}[i2] + str2, 0).show();
            return;
        }
        if (intent.hasExtra("gpu")) {
            String[] order = {"auto", "turnip", "system"};
            String cur = Device.gpuDriver(this);
            int k = 0;
            for (int j = 0; j < order.length; j++) if (order[j].equals(cur)) k = j;
            String next = order[(k + 1) % order.length];
            Device.setGpuDriver(this, next);
            String what = next.equals("auto") ? "automatic (" + (Device.isQualcomm() ? "Turnip" : "phone's own") + ")" : next.equals("turnip") ? "Turnip (Adreno)" : "phone's own driver";
            Toast.makeText(this, "GPU driver: " + what + (Session.get(getApplication()).running() ? " from the next start" : ""), 1).show();
            return;
        }
        if (intent.hasExtra("buttons")) {
            String stringExtra = intent.getStringExtra("buttons");
            Device.setButtons(this, stringExtra);
            if ("ps".equals(stringExtra)) {
                str = "PlayStation";
            } else {
                str = "odin".equals(stringExtra) ? "Odin" : "Xbox";
            }
            Toast.makeText(this, str + " button pictures" + str2, 0).show();
        }
    }

    @Override // android.app.Activity
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        iconMenu(intent);
    }

    @Override // android.app.Activity
    protected void onSaveInstanceState(Bundle bundle) {
        super.onSaveInstanceState(bundle);
        bundle.putBoolean("launched", this.launched);
    }

    @Override // android.app.Activity, android.view.Window.Callback
    public void onWindowFocusChanged(boolean z) {
        super.onWindowFocusChanged(z);
        if (z) {
            hideBars();
        }
    }

    private void hideBars() {
        getWindow().getDecorView().setSystemUiVisibility(5894);
    }

    @Override // android.app.Activity
    public void onBackPressed() {
        if (this.working) {
            return;
        }
        super.onBackPressed();
    }

    @Override // android.app.Activity
    protected void onPause() {
        super.onPause();
        if (this.launched) {
            this.leftAfterLaunch = true;
        }
    }

    @Override // android.app.Activity
    protected void onResume() {
        super.onResume();
        if (this.launched) {
            if (this.leftAfterLaunch || this.restored) {
                this.leftAfterLaunch = false;
                this.restored = false;
                Session.get(getApplication()).returned(this);
            }
        }
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void show(final String str, final int i) {
        runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda5
            @Override // java.lang.Runnable
            public final void run() {
                Start.this.m24lambda$show$0$comfsfixpopfsStart(i, str);
            }
        });
    }

    /* JADX INFO: renamed from: lambda$show$0$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m24lambda$show$0$comfsfixpopfsStart(int i, String str) {
        TextView textView = this.status;
        if (i >= 0) {
            str = str + "  " + i + "%";
        }
        textView.setText(str);
        this.bar.setVisibility(i >= 0 ? 0 : 8);
        if (i >= 0) {
            this.bar.setProgress(i);
        }
    }

    private void go() {
        if (this.working) {
            return;
        }
        this.working = true;
        runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda6
            @Override // java.lang.Runnable
            public final void run() {
                Start.this.m15lambda$go$0$comfsfixpopfsStart();
            }
        });
        new Thread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda7
            @Override // java.lang.Runnable
            public final void run() {
                Start.this.m16lambda$go$1$comfsfixpopfsStart();
            }
        }, "popfs-start").start();
    }

    /* JADX INFO: renamed from: lambda$go$0$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m15lambda$go$0$comfsfixpopfsStart() {
        this.pick.setVisibility(8);
        this.pickDir.setVisibility(8);
        this.hint.setVisibility(8);
    }

    /* JADX INFO: renamed from: lambda$go$1$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m16lambda$go$1$comfsfixpopfsStart() {
        try {
            if (!Setup.systemReady(this)) {
                show("Preparing (first start only)", 0);
                if (!Setup.installSystem(this, this::show)) {
                    fail("Could not prepare the system files. Is there enough free space?");
                    return;
                }
            }
            if (!Setup.containerReady(this)) {
                show("Preparing (first start only)", -1);
            }
            if (!Setup.createContainer(this)) {
                fail("Could not prepare the game's environment.");
                return;
            }
            if (!Setup.gameReady(this)) {
                File file = getExternalFilesDir(null) == null ? null : new File(getExternalFilesDir(null), "PoPTFS.pak");
                if (file != null && file.isFile()) {
                    FileInputStream fileInputStream = new FileInputStream(file);
                    try {
                        String strImportPak = Setup.importPak(this, fileInputStream, file.length(), this::show);
                        fileInputStream.close();
                        if (strImportPak != null) {
                            fail(strImportPak);
                            return;
                        }
                        file.delete();
                    } catch (Throwable th) {
                        try {
                            fileInputStream.close();
                        } catch (Throwable th2) {
                            th.addSuppressed(th2);
                        }
                        throw th;
                    }
                } else {
                    this.working = false;
                    runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda10
                        @Override // java.lang.Runnable
                        public final void run() {
                            Start.this.m17lambda$go$2$comfsfixpopfsStart();
                        }
                    });
                    return;
                }
            }
            File[] fileArrListFiles = getExternalFilesDir(null) != null ? getExternalFilesDir(null).listFiles() : null;
            if (fileArrListFiles != null) {
                for (File file2 : fileArrListFiles) {
                    if (file2.isFile() && file2.getName().toLowerCase().endsWith(".pak")) {
                        FileInputStream fileInputStream2 = new FileInputStream(file2);
                        try {
                            String strImportPak2 = Setup.importPak(this, fileInputStream2, file2.length(), this::show);
                            fileInputStream2.close();
                            if (strImportPak2 != null) {
                                fail(file2.getName() + ": " + strImportPak2);
                                return;
                            }
                            file2.delete();
                        } catch (Throwable th3) {
                            try {
                                fileInputStream2.close();
                            } catch (Throwable th4) {
                                th3.addSuppressed(th4);
                            }
                            throw th3;
                        }
                    }
                }
            }
            show("", -1);
            Setup.importSaves(this);
            this.working = false;
            runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda11
                @Override // java.lang.Runnable
                public final void run() {
                    Start.this.showMenu();
                }
            });
        } catch (Exception e) {
            Log.e("PoPFS", "start", e);
            fail("Something went wrong: " + e);
        }
    }

    /* JADX INFO: renamed from: lambda$go$2$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m17lambda$go$2$comfsfixpopfsStart() {
        this.status.setText("The game files are needed once.");
        this.bar.setVisibility(8);
        this.pick.setVisibility(0);
        this.pickDir.setVisibility(0);
        this.hint.setText("Copy your PC game folder (the one with \"Prince of Persia.exe\") to this device and choose it here.\nOr choose a PoPTFS.pak file.");
        this.hint.setVisibility(0);
        this.pickDir.requestFocus();
    }

    private TextView menuItem(String str) {
        TextView textView = new TextView(this);
        final float f = getResources().getDisplayMetrics().density;
        textView.setText(str);
        textView.setTextSize(2, 17.0f);
        textView.setTextColor(-854277);
        textView.setGravity(17);
        int i = (int) (22.0f * f);
        int i2 = (int) (10.0f * f);
        textView.setPadding(i, i2, i, i2);
        textView.setFocusable(true);
        textView.setFocusableInTouchMode(false);
        textView.setClickable(true);
        final GradientDrawable gradientDrawable = new GradientDrawable();
        float f2 = 8.0f * f;
        gradientDrawable.setCornerRadius(f2);
        gradientDrawable.setColor(-2146428896);
        gradientDrawable.setStroke((int) (1.5f * f), 1627389951);
        textView.setBackground(gradientDrawable);
        textView.setOnFocusChangeListener(new View.OnFocusChangeListener() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda3
            @Override // android.view.View.OnFocusChangeListener
            public final void onFocusChange(View view, boolean z) {
                Start.lambda$menuItem$0(gradientDrawable, f, view, z);
            }
        });
        LinearLayout.LayoutParams layoutParams = new LinearLayout.LayoutParams(-2, -2);
        int i3 = (int) f2;
        layoutParams.rightMargin = i3;
        layoutParams.leftMargin = i3;
        textView.setLayoutParams(layoutParams);
        return textView;
    }

    static /* synthetic */ void lambda$menuItem$0(GradientDrawable gradientDrawable, float f, View view, boolean z) {
        gradientDrawable.setColor(z ? -534095220 : -2146428896);
        gradientDrawable.setStroke((int) ((z ? 2.5f : 1.5f) * f), z ? -1 : 1627389951);
    }

    private void refreshMenu() {
        this.mFps.setText("Frame rate: " + Device.frameCap(this));
        this.mQuality.setText("Quality: " + QUALITY[Device.quality(this)]);
        String g = Device.gpuDriver(this);
        this.mGpu.setText("GPU driver: " + (g.equals("turnip") ? "Turnip" : g.equals("system") ? "Phone's own" : "Auto"));
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void showMenu() {
        if (this.menu == null) {
            LinearLayout linearLayout = new LinearLayout(this);
            this.menu = linearLayout;
            linearLayout.setOrientation(0);
            this.menu.setGravity(17);
            this.mPlay = menuItem("Play");
            this.mFps = menuItem("");
            this.mQuality = menuItem("");
            this.mGpu = menuItem("");
            this.mGpu.setOnClickListener(v -> {
                String g = Device.gpuDriver(this);
                Device.setGpuDriver(this, g.equals("auto") ? "turnip" : g.equals("turnip") ? "system" : "auto");
                refreshMenu();
            });
            this.mPlay.setOnClickListener(new View.OnClickListener() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda14
                @Override // android.view.View.OnClickListener
                public final void onClick(View view) {
                    Start.this.m25lambda$showMenu$0$comfsfixpopfsStart(view);
                }
            });
            this.mFps.setOnClickListener(new View.OnClickListener() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda15
                @Override // android.view.View.OnClickListener
                public final void onClick(View view) {
                    Start.this.m26lambda$showMenu$1$comfsfixpopfsStart(view);
                }
            });
            this.mQuality.setOnClickListener(new View.OnClickListener() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda16
                @Override // android.view.View.OnClickListener
                public final void onClick(View view) {
                    Start.this.m27lambda$showMenu$2$comfsfixpopfsStart(view);
                }
            });
            this.menu.addView(this.mPlay);
            if (Device.canDo120(this)) {
                this.menu.addView(this.mFps);
            }
            this.menu.addView(this.mQuality);
            this.menu.addView(this.mGpu);
            FrameLayout.LayoutParams layoutParams = new FrameLayout.LayoutParams(-1, -2, 80);
            layoutParams.bottomMargin = (int) (getResources().getDisplayMetrics().density * 64.0f);
            ((FrameLayout) this.status.getParent().getParent()).addView(this.menu, layoutParams);
        }
        refreshMenu();
        this.status.setText("");
        this.bar.setVisibility(8);
        this.hint.setVisibility(8);
        this.menu.setVisibility(0);
        this.mPlay.requestFocus();
    }

    /* JADX INFO: renamed from: lambda$showMenu$0$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m25lambda$showMenu$0$comfsfixpopfsStart(View view) {
        play();
    }

    /* JADX INFO: renamed from: lambda$showMenu$1$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m26lambda$showMenu$1$comfsfixpopfsStart(View view) {
        Device.setFrameCap(this, Device.frameCap(this) >= 120 ? 60 : 120);
        refreshMenu();
    }

    /* JADX INFO: renamed from: lambda$showMenu$2$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m27lambda$showMenu$2$comfsfixpopfsStart(View view) {
        Device.setQuality(this, (Device.quality(this) + 2) % 3);
        refreshMenu();
    }

    @Override // android.app.Activity, android.view.Window.Callback
    public boolean dispatchKeyEvent(KeyEvent keyEvent) {
        LinearLayout linearLayout = this.menu;
        if (linearLayout != null && linearLayout.getVisibility() == 0 && !this.working) {
            int keyCode = keyEvent.getKeyCode();
            if (keyCode == 96 || keyCode == 97 || keyCode == 99 || keyCode == 100 || keyCode == 108) {
                if (keyEvent.getAction() == 1) {
                    View currentFocus = keyCode == 108 ? this.mPlay : getCurrentFocus();
                    if (currentFocus == null) {
                        currentFocus = this.mPlay;
                    }
                    currentFocus.performClick();
                }
                return true;
            }
        }
        return super.dispatchKeyEvent(keyEvent);
    }

    private void play() {
        if (this.working || this.launched) {
            return;
        }
        this.working = true;
        this.menu.setVisibility(8);
        new Thread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda1
            @Override // java.lang.Runnable
            public final void run() {
                Start.this.m22lambda$play$0$comfsfixpopfsStart();
            }
        }, "popfs-play").start();
    }

    /* JADX INFO: renamed from: lambda$play$0$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m22lambda$play$0$comfsfixpopfsStart() {
        try {
            Setup.syncFix(this);
            Setup.applyQuality(this);
            Setup.applyMemoryOrder(this);
            Log.i("PoPFS", "controller for player 1: " + Setup.assignController(this) + ", frame rate " + Device.frameCap(this) + ", quality " + Device.quality(this) + ", buttons " + Device.buttons(this) + ", fps counter " + Device.showFps(this));
            this.working = false;
            this.launched = true;
            runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda0
                @Override // java.lang.Runnable
                public final void run() {
                    Start.this.m23lambda$play$1$comfsfixpopfsStart();
                }
            });
        } catch (Exception e) {
            Log.e("PoPFS", "play", e);
            fail("Something went wrong: " + e);
        }
    }

    /* JADX INFO: renamed from: lambda$play$1$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m23lambda$play$1$comfsfixpopfsStart() {
        Session.get(getApplication()).launch(this);
    }

    private void fail(final String str) {
        this.working = false;
        runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda2
            @Override // java.lang.Runnable
            public final void run() {
                Start.this.m14lambda$fail$0$comfsfixpopfsStart(str);
            }
        });
    }

    /* JADX INFO: renamed from: lambda$fail$0$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m14lambda$fail$0$comfsfixpopfsStart(String str) {
        this.status.setText(str);
        this.bar.setVisibility(8);
    }

    private void chooseFolder() {
        Intent intent = new Intent("android.intent.action.OPEN_DOCUMENT_TREE");
        try {
            startActivityForResult(intent, PICK_DIR);
        } catch (Exception e) {
            fail("No folder chooser on this device.");
        }
    }

    private void importFolderDone(String err) {
        this.working = false;
        if (err != null) {
            runOnUiThread(() -> m19lambda$onActivityResult$1$comfsfixpopfsStart(err));
        } else {
            runOnUiThread(() -> { this.hint.setText("Imported. You can delete the copied game folder from the device now."); this.hint.setVisibility(0); });
            go();
        }
    }

    private void choosePak() {
        Intent intent = new Intent("android.intent.action.OPEN_DOCUMENT");
        intent.addCategory("android.intent.category.OPENABLE");
        intent.setType("*/*");
        try {
            startActivityForResult(intent, PICK);
        } catch (Exception e) {
            fail("No file chooser on this device. Put PoPTFS.pak into Android/data/" + getPackageName() + "/files instead.");
        }
    }

    @Override // android.app.Activity
    protected void onActivityResult(int i, int i2, Intent intent) {
        super.onActivityResult(i, i2, intent);
        if (i == PICK_DIR && i2 == -1 && intent != null && intent.getData() != null) {
            final Uri tree = intent.getData();
            this.working = true;
            this.pick.setVisibility(8);
            this.pickDir.setVisibility(8);
            this.hint.setVisibility(8);
            new Thread(() -> {
                String err;
                try { err = Setup.importFolder(this, tree, this::show); }
                catch (Exception e) { Log.e("PoPFS", "folder import", e); err = "Import failed: " + e.getMessage(); }
                importFolderDone(err);
            }, "popfs-import-folder").start();
            return;
        }
        if (i != PICK || i2 != -1 || intent == null || intent.getData() == null) {
            return;
        }
        final Uri data = intent.getData();
        this.working = true;
        this.pick.setVisibility(8);
        this.hint.setVisibility(8);
        new Thread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda8
            @Override // java.lang.Runnable
            public final void run() {
                Start.this.m18lambda$onActivityResult$0$comfsfixpopfsStart(data);
            }
        }, "popfs-import").start();
    }

    /* JADX INFO: renamed from: lambda$onActivityResult$0$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m18lambda$onActivityResult$0$comfsfixpopfsStart(Uri uri) {
        final String strImportPak;
        int columnIndex;
        long j = -1;
        try {
            Cursor cursorQuery = getContentResolver().query(uri, null, null, null, null);
            if (cursorQuery != null) {
                try {
                    if (cursorQuery.moveToFirst() && (columnIndex = cursorQuery.getColumnIndex("_size")) >= 0 && !cursorQuery.isNull(columnIndex)) {
                        j = cursorQuery.getLong(columnIndex);
                    }
                } catch (Throwable th) {
                    if (cursorQuery != null) {
                        try {
                            cursorQuery.close();
                        } catch (Throwable th2) {
                            th.addSuppressed(th2);
                        }
                    }
                    throw th;
                }
            }
            if (cursorQuery != null) {
                cursorQuery.close();
            }
        } catch (Exception e) {
        }
        String result;
        try (InputStream inputStreamOpenInputStream = getContentResolver().openInputStream(uri)) {
            result = Setup.importPak(this, inputStreamOpenInputStream, j, this::show);
        } catch (Exception e2) {
            result = "Could not read the file: " + e2.getMessage();
        }
        strImportPak = result;
        this.working = false;
        if (strImportPak != null) {
            runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda12
                @Override // java.lang.Runnable
                public final void run() {
                    Start.this.m19lambda$onActivityResult$1$comfsfixpopfsStart(strImportPak);
                }
            });
        } else {
            runOnUiThread(new Runnable() { // from class: com.fsfix.popfs.Start$$ExternalSyntheticLambda13
                @Override // java.lang.Runnable
                public final void run() {
                    Start.this.m20lambda$onActivityResult$2$comfsfixpopfsStart();
                }
            });
            go();
        }
    }

    /* JADX INFO: renamed from: lambda$onActivityResult$1$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m19lambda$onActivityResult$1$comfsfixpopfsStart(String str) {
        this.status.setText(str);
        this.bar.setVisibility(8);
        this.pick.setVisibility(0);
        this.pickDir.setVisibility(0);
    }

    /* JADX INFO: renamed from: lambda$onActivityResult$2$com-fsfix-popfs-Start, reason: not valid java name */
    /* synthetic */ void m20lambda$onActivityResult$2$comfsfixpopfsStart() {
        this.hint.setText("Imported. You can delete PoPTFS.pak from the device now.");
        this.hint.setVisibility(0);
    }
}
