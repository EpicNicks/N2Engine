package com.n2engine.player;

import android.content.pm.PackageManager;
import android.os.Bundle;
import android.view.View;

import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import com.google.androidgamesdk.GameActivity;

import java.util.Arrays;

/**
 * The game's activity (build targets stage 8; docs/android.html): a GameActivity whose native side is libn2game.so
 * (players/android/native). Immersive: the system bars hide until swiped in.
 */
public class N2Activity extends GameActivity {
    static {
        System.loadLibrary("c++_shared");
        System.loadLibrary("n2game");
    }

    private AllowedOrientations orientations;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // Before super.onCreate, so the window the engine starts on has an allowed shape
        orientations = AllowedOrientations.apply(this, Arrays.asList(allowedDirections().split(",")));
        super.onCreate(savedInstanceState);
        BackToGame.attach(this);
        hideSystemBars();
    }

    @Override
    protected void onResume() {
        super.onResume();
        orientations.onResume();
    }

    @Override
    protected void onPause() {
        orientations.onPause();
        super.onPause();
    }

    /** The manifest's n2.orientations (build.targets.android.orientations); empty when it can't be read: every direction */
    private String allowedDirections() {
        try {
            Bundle metaData = getPackageManager().getActivityInfo(getComponentName(), PackageManager.GET_META_DATA).metaData;
            return metaData == null ? "" : metaData.getString("n2.orientations", "");
        } catch (PackageManager.NameNotFoundException e) {
            return "";
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideSystemBars();
        }
    }

    private void hideSystemBars() {
        View decor = getWindow().getDecorView();
        WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
        WindowInsetsControllerCompat controller = WindowCompat.getInsetsController(getWindow(), decor);
        controller.hide(WindowInsetsCompat.Type.systemBars());
        controller.setSystemBarsBehavior(WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
    }
}
