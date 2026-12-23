package com.limelight.remote_ultra;

import android.content.Intent;
import android.os.SystemClock;
import android.widget.Toast;

import com.limelight.LimeLog;
import com.limelight.R;
import com.limelight.preferences.PreferenceConfiguration;

/** Reopens a stream after an outage and on return to the app. */
public class Reconnect {
    // Signs of life of the only stream there can be, 0 for none yet. Written by the threads of common-c.
    private static volatile long firstVideo, lastVideo, lastAudio;

    private static volatile boolean reopening;

    private final GameHooks hooks;
    private Attempt current;
    private PreferenceConfiguration prefs;
    private volatile long connectedAt;
    private boolean leaving;
    private boolean inPictureInPicture;
    /** The screen went away: nothing may open on its own any more. */
    private volatile boolean stopped;
    /** The stream ended for good, which its user was told. */
    private volatile boolean over;

    Reconnect(GameHooks hooks) {
        this.hooks = hooks;
    }

    /** A new stream begins, and the one before it is gone. */
    public static void onStreamStarting() {
        firstVideo = lastVideo = lastAudio = 0;
    }

    public static void onVideo() {
        lastVideo = SystemClock.elapsedRealtime();
        if (firstVideo == 0) {
            firstVideo = lastVideo;
        }
    }

    public static void onAudio() {
        lastAudio = SystemClock.elapsedRealtime();
    }

    /** Whether the stream being set up may end another app on the host. Not one that opens by itself: nobody was asked. */
    public static boolean mayQuitOtherApp() {
        return !reopening;
    }

    /** Before the connection is set up. Changes to prefs hold for this stream only. */
    public void readExtras(Intent intent, PreferenceConfiguration prefs) {
        this.prefs = prefs;
        ReturnToApp.forget(hooks.game);
        current = ReopenActivity.readAttempt(intent);
        reopening = current != null;
        if (current != null && current.bitrateKbps > 0) {
            prefs.bitrate = current.bitrateKbps;
        }
    }

    void onConnected() {
        connectedAt = SystemClock.elapsedRealtime();
        if (current != null && current.fullBitrateKbps > 0) {
            Toast.makeText(hooks.game, R.string.remote_ultra_quality_lowered, Toast.LENGTH_LONG).show();
        }
    }

    /** Android finishes this screen when another app covers it, so only here a close by the user can be told apart. */
    void onPause() {
        leaving = !hooks.game.isFinishing() && !inPictureInPicture;
    }

    void onPictureInPicture(boolean isPip) {
        inPictureInPicture = isPip;
        if (isPip) {
            leaving = false; // closing the small window is a close, and turning the screen off looks the same
        }
    }

    /** Another stream takes over: this one must not wait for the user's return, even if it was paused already. */
    void onReplaced() {
        leaving = false;
    }

    void onStop() {
        stopped = true;
        if (leaving && !over && prefs != null) {
            ReturnToApp.remember(hooks.game);
        }
    }

    /** Not on the UI thread. True: we deal with the end of the stream, so Game does nothing about it. */
    public boolean onConnectionTerminated(int errorCode) {
        // Read before the current time, or a sign could be newer than it
        long first = firstVideo;
        long last = lastVideo;
        long life = Math.max(connectedAt, Math.max(last, lastAudio));
        long now = SystemClock.elapsedRealtime();

        Attempt next = null;
        if (!Attempt.endedByHost(errorCode, life == 0 ? 0 : now - life)) {
            next = Attempt.afterTermination(current, errorCode, first == 0 ? -1 : last - first, prefs.bitrate, now);
        }
        return reopen(next, errorCode);
    }

    /** The same for a stream that failed to start. Also runs after {@link #onStop}, when the user left while it connected. */
    public boolean onStageFailed(int errorCode) {
        return reopen(Attempt.afterFailedLaunch(current, SystemClock.elapsedRealtime()), errorCode);
    }

    private boolean reopen(Attempt next, int errorCode) {
        if (stopped) {
            return true;
        }
        if (next == null) {
            over = true;
            return false;
        }

        LimeLog.warning("Connection lost: " + errorCode + ". Reopening the stream");
        hooks.game.runOnUiThread(() -> {
            // The user's request to leave wins
            if (stopped || hooks.game.isFinishing()) {
                return;
            }
            if (inPictureInPicture) {
                // The user looks at another app, which ours must not cover.
                // shortcut: if that app is ours, the stream waits for the next return to a list, check which screen is in front if that bothers people
                ReturnToApp.remember(hooks.game);
            }
            else {
                leaving = false; // or Cancel would only bring the search back
                hooks.game.startActivity(ReopenActivity.intent(hooks.game, hooks.game.getIntent(), next));
            }
            hooks.game.finish();
        });
        return true;
    }
}
