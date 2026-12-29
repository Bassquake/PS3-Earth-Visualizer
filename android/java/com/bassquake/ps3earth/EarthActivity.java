package com.bassquake.ps3earth;

import android.content.Context;
import android.view.SurfaceHolder;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/** Almost everything happens in SDL and in src/main.cpp, which is built as libmain.so. */
public class EarthActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    /** Returns when the program has finished its picture and let go of the window. */
    static native void stopDrawing();

    /** Android takes the window away as soon as surfaceDestroyed returns, so nothing may be drawing on it by then. */
    private static class EarthSurface extends SDLSurface {
        EarthSurface(Context context) {
            super(context);
        }

        @Override
        public void surfaceDestroyed(SurfaceHolder holder) {
            stopDrawing();
            super.surfaceDestroyed(holder);
        }
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new EarthSurface(context);
    }
}
