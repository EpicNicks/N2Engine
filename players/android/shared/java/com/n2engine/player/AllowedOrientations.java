package com.n2engine.player;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.graphics.Point;
import android.provider.Settings;
import android.view.Display;
import android.view.OrientationEventListener;
import android.view.Surface;

import java.util.Collection;

/**
 * Holds an activity to the directions a project allows (build.targets.android.orientations; docs/android.html
 * #orientations). Where Android has a screen orientation that does exactly that, the system follows the device. Else the
 * activity follows the orientation sensor itself and asks for one allowed direction at a time.
 *
 * <p>The directions are shapes of the screen: a portrait is taller than wide, a landscape wider than tall. On a device
 * held upright first (a phone), landscape-left has the top of the device on the left. On a device whose natural
 * orientation is landscape (many tablets), landscape-left is that natural orientation, as Android's own "landscape" is.
 *
 * <p>The rotation lock: it applies to all four directions and to mixed sets, not to both landscapes or both portraits,
 * which turn as Android's sensor modes do.
 *
 * <p>An activity calls {@link #apply} in onCreate, before super.onCreate, and hands the result its onResume and onPause.
 * Shared by the engine's player (N2Activity) and other apps that run it.
 */
public final class AllowedOrientations {
    /**
     * A quarter turn anticlockwise from one to the next on a portrait-natural device, as
     * tools/n2build/lib/orientations.mjs lists them. FIXED is the screen orientation of each
     */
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

    private final Activity activity;
    private final int allowed;
    /** The activity's own following of the sensor; null while the system follows the set */
    private OrientationEventListener sensor;

    private AllowedOrientations(Activity activity, int allowed) {
        this.activity = activity;
        this.allowed = allowed;
    }

    /** Asks for the allowed directions. names holds them (unknown ones are ignored; none known means all) */
    public static AllowedOrientations apply(Activity activity, Collection<String> names) {
        int allowed = 0;
        for (int i = 0; i < DIRECTIONS.length; i++) {
            if (names.contains(DIRECTIONS[i])) {
                allowed |= 1 << i;
            }
        }
        AllowedOrientations orientations = new AllowedOrientations(activity, allowed == 0 ? ALL : allowed);
        orientations.configure();
        return orientations;
    }

    public void onResume() {
        // The display may be another one by now (a foldable), with another natural orientation
        configure();
        if (sensor != null && sensor.canDetectOrientation()) {
            sensor.enable();
        }
    }

    public void onPause() {
        if (sensor != null) {
            sensor.disable();
        }
    }

    private void configure() {
        Integer system = systemOrientation();
        if (system != null) {
            onPause();
            sensor = null;
            activity.setRequestedOrientation(system);
        } else if (sensor == null) {
            sensor = follow();
        }
    }

    /**
     * The screen orientation that does exactly what the set asks on this device, or null when Android has none. Its sensor
     * modes (and every mode but fullUser and fullSensor) leave out the display's half turn, ROTATION_180, unless the
     * device is configured to allow every rotation: a pair holding that direction is followed here instead.
     */
    private Integer systemOrientation() {
        if (allowed == ALL) {
            return ActivityInfo.SCREEN_ORIENTATION_FULL_USER;
        }
        if (Integer.bitCount(allowed) == 1) {
            return FIXED[Integer.numberOfTrailingZeros(allowed)];
        }
        boolean holdsHalfTurn = (allowed & 1 << directionOf(2)) != 0;
        if (allowed == LANDSCAPES && !holdsHalfTurn) {
            return ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
        }
        if (allowed == PORTRAITS && !holdsHalfTurn) {
            return ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT;
        }
        return null;
    }

    /**
     * The direction at a number of the device's anticlockwise quarter turns from its natural orientation (the count
     * Surface's rotations make). A landscape-natural device starts a direction further on. A few devices are configured to
     * turn the other way (config_reverseDefaultRotation); that is not allowed for here
     */
    @SuppressWarnings("deprecation") // The successors of getDefaultDisplay and getRealSize need Android 11 or later
    private int directionOf(int quarters) {
        Display display = activity.getWindowManager().getDefaultDisplay();
        Point size = new Point();
        display.getRealSize(size); // the display's, not a window's: multi-window
        int rotation = display.getRotation();
        boolean turned = rotation == Surface.ROTATION_90 || rotation == Surface.ROTATION_270;
        // A square display counts as portrait-natural
        boolean naturalLandscape = turned ? size.x < size.y : size.x > size.y;
        return (quarters + (naturalLandscape ? 1 : 0)) % 4;
    }

    private OrientationEventListener follow() {
        // Start in the screen's direction when it is allowed
        int start = directionOf(quarterOfScreen());
        for (int i = 0; (allowed & 1 << start) == 0; i++) {
            start = PREFERENCE[i];
        }
        activity.setRequestedOrientation(FIXED[start]);
        final int first = start;
        final boolean obeysLock = allowed != PORTRAITS && allowed != LANDSCAPES;
        return new OrientationEventListener(activity) {
            private int current = first;

            @Override
            public void onOrientationChanged(int degrees) {
                if (degrees == ORIENTATION_UNKNOWN || obeysLock
                        && Settings.System.getInt(activity.getContentResolver(), Settings.System.ACCELEROMETER_ROTATION, 0) == 0) {
                    return;
                }
                // The sensor counts clockwise turns of the device; the quarters here go anticlockwise
                int anticlockwise = (360 - degrees) % 360;
                int quarter = (anticlockwise + 45) / 90 % 4;
                int off = Math.abs((anticlockwise - quarter * 90 + 540) % 360 - 180);
                if (off > SNAP_DEGREES) {
                    return;
                }
                int direction = directionOf(quarter);
                if (direction != current && (allowed & 1 << direction) != 0) {
                    current = direction;
                    activity.setRequestedOrientation(FIXED[direction]);
                }
            }
        };
    }

    /** The anticlockwise quarter turns the screen is drawn for now */
    @SuppressWarnings("deprecation")
    private int quarterOfScreen() {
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
