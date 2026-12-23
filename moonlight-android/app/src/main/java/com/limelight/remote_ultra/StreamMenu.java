package com.limelight.remote_ultra;

/** The menu over the stream and its quality line; both go into R.id.remoteUltraLayer. */
public class StreamMenu {
    private final GameHooks hooks;

    StreamMenu(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onCreate() {}

    /** In picture-in-picture nothing of ours may cover the small picture. */
    public void onPictureInPicture(boolean active) {}

    /** Not on the UI thread, about once a second while pictures arrive. */
    public void onVideoStats(int width, int height, float shownFps, int framesLost, int framesTotal) {}
}
