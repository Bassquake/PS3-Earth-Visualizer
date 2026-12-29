package com.bassquake.vr.ps3earth;

import org.libsdl.app.SDLActivity;

/** Everything happens in SDL and in src/main.cpp and src/vr.h, which are built as libmain.so. */
public class VrActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }
}
