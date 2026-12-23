package com.limelight.remote_ultra;

/** Reopens a stream after an outage and on return to the app. */
public class Reconnect {
    private final GameHooks hooks;

    Reconnect(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onConnected() {}

    void onStop() {}

    /** Not on the UI thread. True: we deal with the end of the stream, so Game does nothing about it. */
    public boolean onConnectionTerminated(int errorCode) {
        return false;
    }
}
