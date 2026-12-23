package com.limelight.remote_ultra;

import android.app.Activity;
import android.app.Application;
import android.content.Intent;
import android.os.Bundle;
import android.os.SystemClock;

import com.limelight.AppView;
import com.limelight.Game;
import com.limelight.PcView;
import com.limelight.ShortcutTrampoline;

/**
 * Android closes the stream's screen when the user switches to another app. This opens the stream again when they come
 * back to the lists that were below it within {@link Attempt#RETURN_LIMIT_MS}.
 * shortcut: forgotten if Android ends the app in the background, save the intent if that bothers people.
 */
final class ReturnToApp implements Application.ActivityLifecycleCallbacks {
    private static ReturnToApp waiting; // UI thread

    private final Intent stream;
    private final long leftAt = SystemClock.elapsedRealtime();

    private ReturnToApp(Intent stream) {
        this.stream = stream;
    }

    static void remember(Game game) {
        forget(game);
        waiting = new ReturnToApp(game.getIntent());
        game.getApplication().registerActivityLifecycleCallbacks(waiting);
    }

    static void forget(Activity activity) {
        if (waiting != null) {
            activity.getApplication().unregisterActivityLifecycleCallbacks(waiting);
            waiting = null;
        }
    }

    @Override
    public void onActivityResumed(Activity activity) {
        if (activity instanceof AppView || activity instanceof PcView) {
            forget(activity);
            long now = SystemClock.elapsedRealtime();
            if (Attempt.mayReturn(leftAt, now)) {
                activity.startActivity(ReopenActivity.intent(activity, stream, Attempt.fresh(now)));
            }
        }
    }

    @Override
    public void onActivityCreated(Activity activity, Bundle state) {
        if (activity instanceof ShortcutTrampoline) {
            forget(activity); // the user chose something else
        }
    }

    @Override public void onActivityStarted(Activity activity) {}
    @Override public void onActivityPaused(Activity activity) {}
    @Override public void onActivityStopped(Activity activity) {}
    @Override public void onActivitySaveInstanceState(Activity activity, Bundle state) {}
    @Override public void onActivityDestroyed(Activity activity) {}
}
