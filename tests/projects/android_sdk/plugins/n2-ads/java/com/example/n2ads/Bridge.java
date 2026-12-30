package com.example.n2ads;

import android.app.Activity;
import com.example.demosdk.DemoAds;
import okio.Buffer;

/** Between the plugin's C++ and the SDK */
public final class Bridge {
    private Bridge() {}

    /** From the game's thread */
    public static void show(Activity activity) {
        activity.runOnUiThread(() -> DemoAds.show(activity, Bridge::frames, (appId, frames) ->
            // Through a library from Maven, to see that it is in the app
            closed(new Buffer().writeUtf8(appId + ", " + frames + " frames while it was there").readUtf8())));
    }

    // src/ads.cpp registers these
    private static native int frames();
    private static native void closed(String text);
}
