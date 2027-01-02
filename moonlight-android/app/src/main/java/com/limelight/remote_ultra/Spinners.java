package com.limelight.remote_ultra;

import android.app.Activity;
import android.graphics.drawable.Animatable;
import android.graphics.drawable.Drawable;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ProgressBar;

/**
 * Android's render thread turns a spinner without the main thread, also after another screen covers it and before its own hears
 * of that. On Android 11 nobody takes those pictures: the render thread then waits up to 4 s for a free buffer, and the main
 * thread for the render thread, so the app freezes. A screen stops them in onPause, which ends before the other one shows.
 */
public final class Spinners {
    private Spinners() {}

    public static void turn(Activity activity, boolean turn) {
        turn(activity.getWindow().getDecorView(), turn);
    }

    private static void turn(View view, boolean turn) {
        if (view instanceof ProgressBar) {
            Drawable spinner = ((ProgressBar) view).getIndeterminateDrawable();
            if (!(spinner instanceof Animatable)) {
                return;
            }
            if (!turn) {
                ((Animatable) spinner).stop();
            }
            else if (view.isShown()) {
                ((Animatable) spinner).start();
            }
        }
        for (int i = 0; view instanceof ViewGroup && i < ((ViewGroup) view).getChildCount(); i++) {
            turn(((ViewGroup) view).getChildAt(i), turn);
        }
    }
}
