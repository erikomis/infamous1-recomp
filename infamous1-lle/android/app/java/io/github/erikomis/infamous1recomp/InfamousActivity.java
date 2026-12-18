package io.github.erikomis.infamous1recomp;

import android.os.Bundle;
import android.view.ViewGroup;
import android.view.WindowManager;

import org.libsdl.app.SDLActivity;

/**
 * SDL's activity running the recompiled EBOOT (libmain.so, entered through
 * SDL_main; infamous1_android.cpp sets up the folders and the environment).
 * inFAMOUS is one executable, so there is no second activity and no spawn.
 * Input: a controller (DualSense or any pad SDL knows), or the on-screen
 * controls (TouchPad.java) when none is connected.
 */
public class InfamousActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        // The NDK's shared C++ runtime first: libSDL2.so and the game need it.
        return new String[] { "c++_shared", "SDL2", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // The on-screen controls, over the game's surface.
        if (!mBrokenLibraries && mLayout != null)
            mLayout.addView(new TouchPad(this), new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    }
}
