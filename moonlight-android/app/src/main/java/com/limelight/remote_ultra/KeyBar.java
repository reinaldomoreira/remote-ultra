package com.limelight.remote_ultra;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Paint;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.limelight.R;

import java.util.LinkedHashMap;
import java.util.Map;

/** The keys a phone's keyboard lacks, in a row that scrolls. */
@SuppressLint("ViewConstructor")
final class KeyBar extends HorizontalScrollView {
    private final KeySender sender;
    private final Keyboard keyboard;
    private final LinearLayout row;
    private final Map<Integer, TextView> modifiers = new LinkedHashMap<>();
    private final int white, dark, accent;

    KeyBar(Context context, Keyboard keyboard, KeySender sender) {
        super(context);
        this.sender = sender;
        this.keyboard = keyboard;
        white = context.getResources().getColor(android.R.color.white);
        dark = context.getResources().getColor(R.color.remote_ultra_key_bar);
        accent = context.getResources().getColor(R.color.remote_ultra_key_down);

        setBackgroundColor(dark);
        setHorizontalScrollBarEnabled(false);
        setFocusable(false); // the picture keeps the focus, and with it the on-screen keyboard
        row = new LinearLayout(context);
        addView(row);

        addKey(KeyMap.ESCAPE, "Esc", 0);
        addKey(KeyMap.TAB, "Tab", 0);
        addModifier(KeyMap.LEFT_CTRL, "Ctrl");
        addModifier(KeyMap.LEFT_ALT, "Alt");
        addModifier(KeyMap.LEFT_SHIFT, "Shift");
        addModifier(KeyMap.LEFT_WIN, "Win");
        addKey(KeyMap.LEFT, "\u2190", R.string.remote_ultra_key_left_arrow);
        addKey(KeyMap.DOWN, "\u2193", R.string.remote_ultra_key_down_arrow);
        addKey(KeyMap.UP, "\u2191", R.string.remote_ultra_key_up_arrow);
        addKey(KeyMap.RIGHT, "\u2192", R.string.remote_ultra_key_right_arrow);
        addKey(KeyMap.DELETE, "Del", 0);
        for (int i = 0; i < 12; i++) {
            addKey(KeyMap.F1 + i, "F" + (i + 1), 0);
        }
    }

    void refresh(KeyMap.Os host) {
        modifiers.get(KeyMap.LEFT_WIN).setText(host == KeyMap.Os.MACOS ? "Cmd" : "Win");
        for (Map.Entry<Integer, TextView> entry : modifiers.entrySet()) {
            final KeySender.State state = sender.barModifier(entry.getKey());
            final TextView view = entry.getValue();
            final boolean locked = state == KeySender.State.LOCKED;
            view.setTextColor(locked ? dark : white);
            view.setBackgroundColor(locked ? white : state == KeySender.State.ONCE ? accent : 0);
            view.setPaintFlags(locked ? view.getPaintFlags() | Paint.UNDERLINE_TEXT_FLAG
                    : view.getPaintFlags() & ~Paint.UNDERLINE_TEXT_FLAG);
            view.setContentDescription(state == KeySender.State.OFF ? view.getText() : getResources().getString(
                    locked ? R.string.remote_ultra_key_locked : R.string.remote_ultra_key_once, view.getText()));
        }
    }

    // shortcut: keeps its size when the stream moves to a display of another density; build it anew if that is too small or large
    private TextView add(String label) {
        final float density = getResources().getDisplayMetrics().density;
        final TextView view = new TextView(getContext());
        view.setText(label);
        view.setTextSize(16);
        view.setTextColor(white);
        view.setGravity(Gravity.CENTER);
        view.setMinWidth(Math.round(52 * density));
        view.setFocusable(false);
        row.addView(view, LinearLayout.LayoutParams.WRAP_CONTENT, Math.round(48 * density));
        return view;
    }

    private void addModifier(final int key, String label) {
        final TextView view = add(label);
        modifiers.put(key, view);
        view.setOnClickListener(v -> keyboard.cycleBarModifier(key));
    }

    /** Pressed when the finger leaves, because it may only be scrolling; a long press holds the key, which repeats it. */
    @SuppressLint("ClickableViewAccessibility")
    private void addKey(final int key, String label, int description) {
        final TextView view = add(label);
        if (description != 0) {
            view.setContentDescription(getResources().getString(description));
        }
        view.setBackgroundResource(R.drawable.remote_ultra_key);
        view.setOnClickListener(v -> keyboard.tap(key));
        view.setOnLongClickListener(v -> {
            if (v.isPressed()) {
                keyboard.hold(key);
            }
            else {
                keyboard.tap(key); // from an accessibility service: no finger will leave
            }
            return true;
        });
        view.setOnTouchListener((v, event) -> {
            if (event.getActionMasked() == MotionEvent.ACTION_UP || event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                sender.release(KeySender.BAR, key);
            }
            return false;
        });
    }
}
