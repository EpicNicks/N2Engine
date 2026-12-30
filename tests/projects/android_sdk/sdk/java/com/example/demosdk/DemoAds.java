package com.example.demosdk;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import java.util.function.IntSupplier;

/** A made-up advertising SDK: an id from the manifest, an activity over the game, and a callback on the UI thread */
public final class DemoAds {
    public interface Listener {
        /** framesWhileCovered: how often the game ran a frame in the second half of the time the advertisement was there */
        void onClosed(String appId, int framesWhileCovered);
    }

    static IntSupplier frames;
    static Listener listener;

    private DemoAds() {}

    public static void show(Activity activity, IntSupplier frames, Listener listener) {
        DemoAds.frames = frames;
        DemoAds.listener = listener;
        activity.startActivity(new Intent(activity, AdActivity.class));
    }

    static String appId(Activity activity) {
        try {
            ApplicationInfo info = activity.getPackageManager().getApplicationInfo(activity.getPackageName(), PackageManager.GET_META_DATA);
            return info.metaData.getString("com.example.demosdk.APP_ID");
        } catch (PackageManager.NameNotFoundException error) {
            throw new IllegalStateException(error);
        }
    }
}
