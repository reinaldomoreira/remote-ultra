package com.limelight.remote_ultra;

import android.content.Intent;

import com.limelight.nvstream.http.NvApp;

/** The host's monitors, which it lists among its apps. */
public final class Monitors {
    private Monitors() {}

    /** Every text field of an app in the host's list, also those that upstream knows. */
    public static void readField(NvApp app, String tag, String text) {}

    /** True for an entry that opens without ending what runs on the host. */
    public static boolean opensBesideRunningApp(NvApp app) {
        return false;
    }

    /** Order in the app list; 0 leaves it to the names. */
    public static int compare(NvApp lhs, NvApp rhs) {
        return 0;
    }

    /** Carries what {@link #readField} found over to the stream's screen. */
    public static void putExtras(Intent intent, NvApp app) {}

    public static void readExtras(Intent intent, NvApp app) {}
}
