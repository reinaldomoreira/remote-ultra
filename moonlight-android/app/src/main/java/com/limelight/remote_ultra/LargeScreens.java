package com.limelight.remote_ultra;

import android.app.Activity;
import android.content.Context;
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
     * @param landscapeOnly for what portrait would spoil: a stretched picture
     */
    public static boolean allowAnyOrientation(Activity activity, boolean landscapeOnly) {
        if (!anyOrientation(Build.VERSION.SDK_INT, isLarge(activity), landscapeOnly)) {
            return false;
        }
        activity.setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
        return true;
    }

    static boolean isLarge(Context context) {
        // The display and not the window, which is smaller in split screen
        DisplayMetrics display = new DisplayMetrics();
        UiHelper.getDisplay(context).getRealMetrics(display);
        return isLarge(display.widthPixels, display.heightPixels, display.density);
    }

    static boolean isLarge(int width, int height, float density) {
        return Math.min(width, height) / density >= SMALLEST_WIDTH_DP;
    }

    static boolean anyOrientation(int sdk, boolean large, boolean landscapeOnly) {
        return sdk >= Build.VERSION_CODES.M // before, Game may give the picture the shape of the display as it was at the start
                && !landscapeOnly
                && large;
    }
}
