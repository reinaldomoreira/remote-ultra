package com.limelight.remote_ultra;

import android.view.MotionEvent;
import android.view.View;

/** Finger gestures and the local zoom of the picture. */
public class Gestures {
    private final GameHooks hooks;

    Gestures(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onStop() {}

    /** Fingers only, no mouse or pen; also their hover events, for which the view may be null. True: upstream's touch handling does not see the event. */
    public boolean onTouch(View view, MotionEvent event) {
        return false;
    }

    /** From the background's coordinates to the picture's; Android itself maps events on the picture. */
    public float toStreamX(float x) {
        return x - hooks.streamView.getX();
    }

    public float toStreamY(float y) {
        return y - hooks.streamView.getY();
    }
}
