package com.example.demosdk;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.TextView;

/** The advertisement: translucent, so the game's window stays while the game's activity is paused */
public final class AdActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        TextView text = new TextView(this);
        text.setText("An advertisement");
        setContentView(text);
        Handler handler = new Handler(Looper.getMainLooper());
        handler.postDelayed(() -> {
            int before = DemoAds.frames.getAsInt();
            handler.postDelayed(() -> {
                DemoAds.listener.onClosed(DemoAds.appId(this), DemoAds.frames.getAsInt() - before);
                finish();
            }, 2000);
        }, 2000);
    }
}
