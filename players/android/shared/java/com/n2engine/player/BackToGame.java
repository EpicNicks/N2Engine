package com.n2engine.player;

import android.view.KeyEvent;

import androidx.activity.OnBackPressedCallback;

import com.google.androidgamesdk.GameActivity;

/**
 * Gives the game the back button and gesture (docs/android.html#back). An app that targets Android 16 (API 36) gets no
 * KEYCODE_BACK there: Android calls the activity's back callbacks instead, and without one it closes the app. The callback
 * here hands the game the key it would have had, pressed and let go.
 *
 * <p>On an older Android the key itself still arrives, GameActivity gives it to the game, and Android never calls this.
 *
 * <p>An activity calls {@link #attach} in onCreate, after super.onCreate. Shared by the engine's player (N2Activity) and
 * other apps that run it.
 */
public final class BackToGame {
    private BackToGame() {
    }

    public static void attach(GameActivity activity) {
        activity.getOnBackPressedDispatcher().addCallback(activity, new OnBackPressedCallback(true) {
            @Override
            public void handleOnBackPressed() {
                activity.onKeyDown(KeyEvent.KEYCODE_BACK, new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_BACK));
                activity.onKeyUp(KeyEvent.KEYCODE_BACK, new KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_BACK));
            }
        });
    }
}
