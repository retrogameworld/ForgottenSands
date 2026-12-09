package com.fsfix.popfs;

import android.view.SurfaceHolder;

/* JADX INFO: compiled from: Movies.java */
final class SurfaceReady implements SurfaceHolder.Callback {
    private final Ready ready;

    /* JADX INFO: compiled from: Movies.java */
    interface Ready {
        void at(SurfaceHolder surfaceHolder);
    }

    SurfaceReady(Ready ready) {
        this.ready = ready;
    }

    @Override // android.view.SurfaceHolder.Callback
    public void surfaceCreated(SurfaceHolder surfaceHolder) {
        this.ready.at(surfaceHolder);
    }

    @Override // android.view.SurfaceHolder.Callback
    public void surfaceChanged(SurfaceHolder surfaceHolder, int i, int i2, int i3) {
    }

    @Override // android.view.SurfaceHolder.Callback
    public void surfaceDestroyed(SurfaceHolder surfaceHolder) {
    }
}
