package com.limelight.remote_ultra;

import java.util.ArrayList;
import java.util.List;
import java.util.Set;
import java.util.TreeSet;

/** Writes down what a {@link KeySender} sends: "+41/2" is the key 0x41 down with the modifiers 2, "-41" up, "'x'" text. */
class FakeHost implements KeySender.Output {
    final List<String> events = new ArrayList<>();
    final Set<Integer> down = new TreeSet<>();
    int timers;

    @Override
    public void key(int key, boolean pressed, byte modifiers, byte flags) {
        if (pressed) {
            down.add(key);
        }
        else {
            down.remove(key);
        }
        events.add((pressed ? "+" : "-") + Integer.toHexString(key) + (pressed && modifiers != 0 ? "/" + modifiers : ""));
    }

    @Override
    public void text(String text) {
        events.add("'" + text + "'");
    }

    @Override
    public void startTimer() {
        timers++;
    }

    @Override
    public void onBarModifiersChanged() {}

    /** What came since the last call. */
    String take() {
        final String all = String.join(" ", events);
        events.clear();
        return all;
    }
}
