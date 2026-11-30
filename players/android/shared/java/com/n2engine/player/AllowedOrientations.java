package com.n2engine.player;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.provider.Settings;
import android.view.OrientationEventListener;
import android.view.Surface;

import java.util.Collection;

/**
 * Holds an activity to the directions a project allows (build.targets.android.orientations; docs/android.html
 * #orientations). Where Android has a screen orientation that means exactly that set, the system follows the device. For
 * any other set (portrait and one landscape, say) the activity follows the orientation sensor itself, while the user's
 * auto-rotate is on, and asks for one allowed direction at a time.
 *
 * <p>A direction says where the top of the device points: landscape-left has it on the left. For a device whose natural
 * orientation is landscape, the names are relative to that natural orientation as they are to a phone's upright one.
 *
 * <p>An activity calls {@link #apply} in onCreate, before super.onCreate, and hands the result its onResume and onPause.
 * Shared by the engine's player (N2Activity) and other apps that run it.
 */
public final class AllowedOrientations {
    /** A quarter turn anticlockwise from one to the next, as tools/n2build/lib/orientations.mjs lists them */
    private static final String[] DIRECTIONS = {"portrait", "landscape-left", "portrait-upside-down", "landscape-right"};
    private static final int[] FIXED = {
            ActivityInfo.SCREEN_ORIENTATION_PORTRAIT,
            ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE,
            ActivityInfo.SCREEN_ORIENTATION_REVERSE_PORTRAIT,
            ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE,
    };
    private static final int ALL = 0b1111;
    private static final int PORTRAITS = 0b0101;
    private static final int LANDSCAPES = 0b1010;
    /** The order a first direction is taken in when the screen's own is not allowed */
    private static final int[] PREFERENCE = {0, 1, 3, 2};
    /** How near a direction the device must be held before it is taken: a device held between two does not flicker */
    private static final int SNAP_DEGREES = 30;

    private final OrientationEventListener sensor;

    private AllowedOrientations(OrientationEventListener sensor) {
        this.sensor = sensor;
    }

    /**
     * Asks the system for the allowed directions. names holds them (unknown ones are ignored; none known means all).
     * Always returns an object, which does nothing when the system can follow the set itself.
     */
    public static AllowedOrientations apply(Activity activity, Collection<String> names) {
        int allowed = 0;
        for (int i = 0; i < DIRECTIONS.length; i++) {
            if (names.contains(DIRECTIONS[i])) {
                allowed |= 1 << i;
            }
        }
        if (allowed == 0) {
            allowed = ALL;
        }
        Integer system = systemOrientation(allowed);
        if (system != null) {
            activity.setRequestedOrientation(system);
            return new AllowedOrientations(null);
        }
        return new AllowedOrientations(follow(activity, allowed));
    }

    public void onResume() {
        if (sensor != null && sensor.canDetectOrientation()) {
            sensor.enable();
        }
    }

    public void onPause() {
        if (sensor != null) {
            sensor.disable();
        }
    }

    /** The screen orientation that means exactly the set, or null when Android has none */
    private static Integer systemOrientation(int allowed) {
        if (allowed == ALL) {
            return ActivityInfo.SCREEN_ORIENTATION_FULL_USER;
        }
        if (allowed == LANDSCAPES) {
            return ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
        }
        if (allowed == PORTRAITS) {
            return ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT;
        }
        return Integer.bitCount(allowed) == 1 ? FIXED[Integer.numberOfTrailingZeros(allowed)] : null;
    }

    private static OrientationEventListener follow(Activity activity, int allowed) {
        // Start in the screen's direction when it is allowed
        int start = quarterOf(activity);
        for (int i = 0; (allowed & 1 << start) == 0; i++) {
            start = PREFERENCE[i];
        }
        activity.setRequestedOrientation(FIXED[start]);
        final int first = start;
        return new OrientationEventListener(activity) {
            private int current = first;

            @Override
            public void onOrientationChanged(int degrees) {
                if (degrees == ORIENTATION_UNKNOWN
                        || Settings.System.getInt(activity.getContentResolver(), Settings.System.ACCELEROMETER_ROTATION, 0) == 0) {
                    return;
                }
                // The sensor counts clockwise turns of the device; the directions go anticlockwise
                int anticlockwise = (360 - degrees) % 360;
                int quarter = (anticlockwise + 45) / 90 % 4;
                int off = Math.abs((anticlockwise - quarter * 90 + 540) % 360 - 180);
                if (quarter != current && off <= SNAP_DEGREES && (allowed & 1 << quarter) != 0) {
                    current = quarter;
                    activity.setRequestedOrientation(FIXED[quarter]);
                }
            }
        };
    }

    /** The direction the screen is drawn in now: Surface's rotation counts the device's anticlockwise quarter turns */
    @SuppressWarnings("deprecation") // Activity.getDisplay is Android 11; the app runs on 8
    private static int quarterOf(Activity activity) {
        switch (activity.getWindowManager().getDefaultDisplay().getRotation()) {
            case Surface.ROTATION_90:
                return 1;
            case Surface.ROTATION_180:
                return 2;
            case Surface.ROTATION_270:
                return 3;
            default:
                return 0;
        }
    }
}
