package com.limelight.remote_ultra;

import android.view.KeyEvent;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

import com.limelight.ui.StreamView;

/** Keys that Android reports ambiguously, and text entry. */
public class Keyboard {
    private final GameHooks hooks;

    Keyboard(GameHooks hooks) {
        this.hooks = hooks;
    }

    void onCreate() {}

    void onStop() {}

    /** On a change upstream forgets which modifiers are down. */
    void onWindowFocusChanged(boolean hasFocus) {}

    /** Key down, repeat or up, before upstream translates it. True: we sent it or dropped it. */
    public boolean onKey(KeyEvent event, byte modifiers) {
        return false;
    }

    /** Null, as in a plain view: the on-screen keyboard then sends key events only. */
    public static InputConnection createInputConnection(StreamView view, EditorInfo outAttrs) {
        return null;
    }
}
