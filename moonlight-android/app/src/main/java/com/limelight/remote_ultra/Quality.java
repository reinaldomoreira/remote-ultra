package com.limelight.remote_ultra;

/** Judges the network by the pictures that got lost: the host does not say when it lowers the quality. */
final class Quality {
    // The host raises the quality again only after a while without losses
    static final int CLEAN_SECONDS = 5;

    private int cleanSeconds = CLEAN_SECONDS;

    /** Once a second. Few pictures alone mean nothing: a host may send only what changes on its screen. */
    void onSecond(int framesLost, int framesTotal) {
        if (framesLost * 20 > framesTotal) { // more than 5%
            cleanSeconds = 0;
        }
        else {
            cleanSeconds++;
        }
    }

    void onSilence() {
        cleanSeconds = 0;
    }

    boolean isGood() {
        return cleanSeconds >= CLEAN_SECONDS;
    }

    static String resolution(int width, int height) {
        int lines = Math.min(width, height); // the same name for a stream in portrait
        return lines == 2160 ? "4K" : lines + "p";
    }
}
