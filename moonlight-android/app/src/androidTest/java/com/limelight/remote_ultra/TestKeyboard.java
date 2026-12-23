package com.limelight.remote_ultra;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.inputmethodservice.InputMethodService;
import android.util.Log;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.widget.TextView;

/**
 * An on-screen keyboard that types what a broadcast says, the way real ones do. The extra "do" holds steps between "|":
 * show, compose:text, commit:text (\n is Enter), delete:count, backspace, enter.
 */
public class TestKeyboard extends InputMethodService {
    private static TestKeyboard instance;

    @Override
    public void onCreate() {
        super.onCreate();
        instance = this;
    }

    @Override
    public View onCreateInputView() {
        final TextView view = new TextView(this); // a plain View would take the whole screen
        view.setHeight(300);
        view.setBackgroundColor(0xFF808080);
        return view;
    }

    @Override
    public boolean onEvaluateFullscreenMode() {
        return false;
    }

    @Override
    public void onStartInput(EditorInfo info, boolean restarting) {
        Log.i("TestKeyboard", "options " + Integer.toHexString(info.imeOptions));
    }

    private void run(String step) {
        final String[] parts = step.split(":", 2);
        final InputConnection connection = getCurrentInputConnection();
        switch (parts[0]) {
            case "show":
                requestShowSelf(0);
                break;
            case "compose":
                connection.setComposingText(parts[1], 1);
                break;
            case "commit":
                connection.commitText(parts[1].replace("\\n", "\n"), 1);
                break;
            case "delete":
                connection.deleteSurroundingText(Integer.parseInt(parts[1]), 0);
                break;
            case "backspace":
                sendDownUpKeyEvents(KeyEvent.KEYCODE_DEL);
                break;
            case "enter":
                sendDownUpKeyEvents(KeyEvent.KEYCODE_ENTER);
                break;
            default:
                throw new IllegalArgumentException(step);
        }
    }

    public static class Commands extends BroadcastReceiver {
        @Override
        public void onReceive(Context context, Intent intent) {
            for (String step : intent.getStringExtra("do").split("\\|")) {
                instance.run(step);
            }
        }
    }
}
