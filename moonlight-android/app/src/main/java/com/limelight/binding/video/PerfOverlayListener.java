package com.limelight.binding.video;

public interface PerfOverlayListener {
    void onPerfUpdate(final String text);
    void onVideoStats(int width, int height, float shownFps, int framesLost, int framesTotal);
}
