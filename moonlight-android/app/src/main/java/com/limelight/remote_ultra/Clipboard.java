package com.limelight.remote_ultra;

/** Shares the clipboard with the host while the stream is in front. */
public class Clipboard {
    private final GameHooks hooks;

    Clipboard(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onConnected() {}

    void onStop() {}

    /** May run before {@link GameHooks#onCreate}. */
    public void onWindowFocusChanged(boolean hasFocus) {}
}
