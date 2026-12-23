package com.limelight.remote_ultra;

import android.content.Intent;

import com.limelight.nvstream.http.NvApp;

/** The host's monitors, which it lists among its apps. */
public final class Monitors {
    private static final String EXTRA_MONITOR = "RemoteUltraMonitor";

    private Monitors() {}

    /** Every text field of an app in the host's list, also those that upstream knows. */
    public static void readField(NvApp app, String tag, String text) {
        if (tag.equals("RemoteUltraMonitor")) {
            // 1: a monitor of the host. 2: opening it creates one
            app.isMonitor = text.equals("1") || text.equals("2");
        }
    }

    /** True for an entry that opens without ending what runs on the host. */
    public static boolean opensBesideRunningApp(NvApp app) {
        return app.isMonitor;
    }

    /** Order in the app list; 0 leaves it to the names. {@link MonitorSections} needs the monitors first. */
    public static int compare(NvApp lhs, NvApp rhs) {
        return Boolean.compare(rhs.isMonitor, lhs.isMonitor);
    }

    /** Carries what {@link #readField} found over to the stream's screen. */
    public static void putExtras(Intent intent, NvApp app) {
        intent.putExtra(EXTRA_MONITOR, app.isMonitor);
    }

    public static void readExtras(Intent intent, NvApp app) {
        app.isMonitor = intent.getBooleanExtra(EXTRA_MONITOR, false);
    }
}
