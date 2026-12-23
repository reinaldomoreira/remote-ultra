package com.limelight.remote_ultra;

import android.content.Intent;

import com.limelight.preferences.PreferenceConfiguration;

/** Reopens a stream after an outage and on return to the app. */
public class Reconnect {
    private final GameHooks hooks;

    Reconnect(GameHooks hooks) {
        this.hooks = hooks;
    }

    /** Before the connection is set up. Changes to prefs hold for this stream only. */
    public void readExtras(Intent intent, PreferenceConfiguration prefs) {}

    void onConnected() {}

    void onStop() {}

    /** Not on the UI thread. True: we deal with the end of the stream, so Game does nothing about it. */
    public boolean onConnectionTerminated(int errorCode) {
        return false;
    }

    /** The same for a stream that failed to start. Also runs after {@link #onStop}, when the user left while it connected. */
    public boolean onStageFailed(int errorCode) {
        return false;
    }
}
