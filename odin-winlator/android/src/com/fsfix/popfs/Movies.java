package com.fsfix.popfs;

import android.app.Activity;
import android.media.MediaPlayer;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.ViewGroup;
import java.io.File;

final class Movies {
    private long baseAt;
    private long basePos;
    private boolean finished;
    private long lastSeek;
    private String name;
    private boolean paused;
    private MediaPlayer player;
    private boolean prepared;
    private SurfaceView view;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Runnable stall = new Runnable() { // from class: com.fsfix.popfs.Movies$$ExternalSyntheticLambda0
        @Override // java.lang.Runnable
        public final void run() {
            Movies.this.stalled();
        }
    };

    Movies() {
    }

    void message(Activity activity, String str, String str2, long j, long j2) {
        if (str.equals("end")) {
            if (str2.equals(this.name)) {
                stop();
                return;
            }
            return;
        }
        if (str.equals("start")) {
            stop();
            start(activity, str2, j, j2);
            return;
        }
        if (this.player == null || !str2.equals(this.name)) {
            return;
        }
        this.basePos = j;
        this.baseAt = j2;
        if (str.equals("pause")) {
            this.paused = true;
            if (this.prepared) {
                try {
                    this.player.pause();
                } catch (Exception e) {
                }
            }
            shown(false);
            return;
        }
        if (str.equals("resume")) {
            this.paused = false;
        }
        shown(true);
        sync();
        this.ui.removeCallbacks(this.stall);
        this.ui.postDelayed(this.stall, 600L);
    }

    private long expected() {
        return this.basePos + (this.paused ? 0L : SystemClock.uptimeMillis() - this.baseAt);
    }

    private void start(Activity activity, String str, long j, long j2) {
        if (activity == null || !Device.hdMovies(activity)) {
            return;
        }
        File file = new File(Setup.gameDir(activity), "videos/HD/" + str + ".mp4");
        if (file.isFile()) {
            this.name = str;
            this.basePos = j;
            this.baseAt = j2;
            this.prepared = false;
            this.paused = false;
            this.finished = false;
            this.lastSeek = 0L;
            try {
                final MediaPlayer mediaPlayer = new MediaPlayer();
                this.player = mediaPlayer;
                mediaPlayer.setDataSource(file.getPath());
                mediaPlayer.setVolume(0.0f, 0.0f);
                mediaPlayer.setOnErrorListener(new MediaPlayer.OnErrorListener() { // from class: com.fsfix.popfs.Movies$$ExternalSyntheticLambda1
                    @Override // android.media.MediaPlayer.OnErrorListener
                    public final boolean onError(MediaPlayer mediaPlayer2, int i, int i2) {
                        return Movies.this.m1lambda$start$0$comfsfixpopfsMovies(mediaPlayer2, i, i2);
                    }
                });
                mediaPlayer.setOnCompletionListener(new MediaPlayer.OnCompletionListener() { // from class: com.fsfix.popfs.Movies$$ExternalSyntheticLambda2
                    @Override // android.media.MediaPlayer.OnCompletionListener
                    public final void onCompletion(MediaPlayer mediaPlayer2) {
                        Movies.this.m2lambda$start$1$comfsfixpopfsMovies(mediaPlayer2);
                    }
                });
                SurfaceView surfaceView = new SurfaceView(activity);
                this.view = surfaceView;
                surfaceView.setZOrderMediaOverlay(true);
                surfaceView.getHolder().addCallback(new SurfaceReady(new SurfaceReady.Ready() { // from class: com.fsfix.popfs.Movies$$ExternalSyntheticLambda3
                    @Override // com.fsfix.popfs.SurfaceReady.Ready
                    public final void at(SurfaceHolder surfaceHolder) {
                        Movies.this.m3lambda$start$2$comfsfixpopfsMovies(mediaPlayer, surfaceHolder);
                    }
                }));
                ((ViewGroup) activity.getWindow().getDecorView()).addView(surfaceView, new ViewGroup.LayoutParams(-1, -1));
                this.ui.removeCallbacks(this.stall);
                this.ui.postDelayed(this.stall, 2500L);
            } catch (Exception e) {
                Log.w("PoPFS", "movie open", e);
                stop();
            }
        }
    }

    /* JADX INFO: renamed from: lambda$start$0$com-fsfix-popfs-Movies, reason: not valid java name */
    /* synthetic */ boolean m1lambda$start$0$comfsfixpopfsMovies(MediaPlayer mediaPlayer, int i, int i2) {
        Log.w("PoPFS", "movie player error " + i + " " + i2);
        stop();
        return true;
    }

    /* JADX INFO: renamed from: lambda$start$1$com-fsfix-popfs-Movies, reason: not valid java name */
    /* synthetic */ void m2lambda$start$1$comfsfixpopfsMovies(MediaPlayer mediaPlayer) {
        this.finished = true;
    }

    /* JADX INFO: renamed from: lambda$start$2$com-fsfix-popfs-Movies, reason: not valid java name */
    /* synthetic */ void m3lambda$start$2$comfsfixpopfsMovies(final MediaPlayer mediaPlayer, SurfaceHolder surfaceHolder) {
        if (this.player != mediaPlayer) {
            return;
        }
        try {
            mediaPlayer.setSurface(surfaceHolder.getSurface());
            mediaPlayer.setOnPreparedListener(new MediaPlayer.OnPreparedListener() { // from class: com.fsfix.popfs.Movies$$ExternalSyntheticLambda4
                @Override // android.media.MediaPlayer.OnPreparedListener
                public final void onPrepared(MediaPlayer mediaPlayer2) {
                    Movies.this.m4lambda$start$3$comfsfixpopfsMovies(mediaPlayer, mediaPlayer2);
                }
            });
            mediaPlayer.prepareAsync();
        } catch (Exception e) {
            Log.w("PoPFS", "movie start", e);
            stop();
        }
    }

    /* JADX INFO: renamed from: lambda$start$3$com-fsfix-popfs-Movies, reason: not valid java name */
    /* synthetic */ void m4lambda$start$3$comfsfixpopfsMovies(MediaPlayer mediaPlayer, MediaPlayer mediaPlayer2) {
        if (this.player != mediaPlayer) {
            return;
        }
        this.prepared = true;
        long jMax = Math.max(0L, expected() + 60);
        mediaPlayer.seekTo(jMax, 3);
        this.lastSeek = SystemClock.uptimeMillis();
        if (!this.paused) {
            mediaPlayer.start();
        }
        Log.i("PoPFS", "HD movie " + this.name + " started at " + jMax + " ms");
    }

    private void sync() {
        MediaPlayer mediaPlayer = this.player;
        if (mediaPlayer == null || !this.prepared || this.finished) {
            return;
        }
        try {
            if (!this.paused && !mediaPlayer.isPlaying()) {
                this.player.start();
            }
            long currentPosition = ((long) this.player.getCurrentPosition()) - expected();
            long jUptimeMillis = SystemClock.uptimeMillis();
            if (Math.abs(currentPosition) > 120 && jUptimeMillis - this.lastSeek > 700) {
                this.player.seekTo(Math.max(0L, expected() + 40), 3);
                this.lastSeek = jUptimeMillis;
                Log.i("PoPFS", "HD movie " + this.name + " resynchronised by " + currentPosition + " ms");
            }
        } catch (Exception e) {
        }
    }

    /* JADX INFO: Access modifiers changed from: private */
    public void stalled() {
        MediaPlayer mediaPlayer = this.player;
        if (mediaPlayer == null || this.finished) {
            return;
        }
        if (this.prepared && !this.paused) {
            try {
                if (mediaPlayer.isPlaying()) {
                    this.player.pause();
                }
            } catch (Exception e) {
            }
        }
        shown(false);
    }

    private void shown(boolean z) {
        SurfaceView surfaceView = this.view;
        if (surfaceView == null) {
            return;
        }
        float f = z ? 0.0f : surfaceView.getResources().getDisplayMetrics().widthPixels * 2.0f;
        if (this.view.getTranslationX() != f) {
            this.view.setTranslationX(f);
            Log.i("PoPFS", "HD movie " + (z ? "shown" : "moved aside (game paused or loading)"));
        }
    }

    void stop() {
        this.ui.removeCallbacks(this.stall);
        MediaPlayer mediaPlayer = this.player;
        if (mediaPlayer != null) {
            try {
                mediaPlayer.release();
            } catch (Exception e) {
            }
            this.player = null;
        }
        SurfaceView surfaceView = this.view;
        if (surfaceView != null) {
            if (surfaceView.getParent() instanceof ViewGroup) {
                ((ViewGroup) this.view.getParent()).removeView(this.view);
            }
            this.view = null;
        }
        this.name = null;
        this.prepared = false;
    }
}
