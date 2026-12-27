package com.limelight.remote_ultra;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.os.Build;
import android.util.DisplayMetrics;

import com.limelight.utils.UiHelper;

/** On tablets and unfolded phones the stream turns with the device; on phones upstream decides. */
public final class LargeScreens {
    private static final int SMALLEST_WIDTH_DP = 600;

    private LargeScreens() {
    }

    /**
     * False: upstream chooses the orientation. Again after each change of the display, as a phone may have been folded.
     * @param landscapeOnly for what portrait would spoil: the gamepad on the screen, whose buttons would overlap, and a stretched picture
     */
    public static boolean allowAnyOrientation(Activity activity, boolean landscapeOnly) {
        // The display and not the window, which is smaller in split screen
        DisplayMetrics display = new DisplayMetrics();
        UiHelper.getDisplay(activity).getRealMetrics(display);
        if (!anyOrientation(Build.VERSION.SDK_INT, display.widthPixels, display.heightPixels, display.density, landscapeOnly)) {
            return false;
        }
        activity.setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
        return true;
    }

    static boolean anyOrientation(int sdk, int width, int height, float density, boolean landscapeOnly) {
        return sdk >= Build.VERSION_CODES.M // before, Game may give the picture the shape of the display as it was at the start
                && !landscapeOnly
                && Math.min(width, height) / density >= SMALLEST_WIDTH_DP;
    }
}
