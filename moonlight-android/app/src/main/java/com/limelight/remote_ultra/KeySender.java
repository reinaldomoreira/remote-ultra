package com.limelight.remote_ultra;

import com.limelight.nvstream.input.KeyboardPacket;
import com.limelight.nvstream.jni.MoonBridge;

import java.text.Normalizer;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Sends keys and text to the host and knows what is down there, so that nothing stays pressed. One thread only, and no
 * Android types.
 */
final class KeySender {
    interface Output {
        void key(int key, boolean down, byte modifiers, byte flags);

        void text(String text);

        /** Runs {@link #onTimer} once, about {@link #WINDOW_MS} from now. */
        void startTimer();

        void onBarModifiersChanged();
    }

    enum State { OFF, ONCE, LOCKED }

    // Who holds a key. It is up on the host when nobody does.
    static final int DEVICE = 1, BAR = 2, TYPING = 4, SOFT = 8;
    private static final int WITH_TAB = 16; // instead of DEVICE, for the modifier that a Mac needs with Tab

    // The protocol library drops what does not fit in its queue of 150 packets, releases included
    static final int EVENTS_PER_WINDOW = 50;
    static final int WINDOW_MS = 20;

    private static final class Held {
        int holders;
        byte flags; // a release must repeat those of its press
    }

    private static final class Event {
        int key; // 0: text
        boolean down;
        byte modifiers;
        byte flags;
        String text;
    }

    private final Output output;
    private final Map<Integer, Held> held = new LinkedHashMap<>();
    private final Map<Integer, State> barModifiers = new LinkedHashMap<>();
    private final ArrayDeque<Event> waiting = new ArrayDeque<>();
    private int sentInWindow;
    private boolean timerRuns;

    KeySender(Output output) {
        this.output = output;
    }

    /** @param modifiers those the event has beyond the keys that are down */
    void press(int holder, int key, byte flags, byte modifiers) {
        Held entry = held.get(key);
        if (entry == null) {
            entry = new Held();
            entry.flags = flags;
            held.put(key, entry);
            sendKey(key, true, modifiers, flags);
        }
        entry.holders |= holder;
    }

    void release(int holder, int key) {
        final Held entry = held.get(key);
        if (entry == null || (entry.holders & holder) == 0) {
            return;
        }
        entry.holders &= ~holder;
        if (entry.holders == 0) {
            held.remove(key);
            sendKey(key, false, (byte) 0, entry.flags);
        }
        if (KeyMap.modifierOf(key) == 0) {
            releaseBarModifiers(false);
        }
    }

    /**
     * A key of a hardware keyboard, after {@link KeyMap#swapForHost}. As in the desktop's keymap.cpp, Alt+Tab is Cmd+Tab
     * on a Mac and Ctrl+Tab stays, so the modifier that is down there changes for Tab, and back for another key.
     */
    void pressDevice(int key, byte flags, byte modifiers, KeyMap.Os host) {
        final boolean tab = key == KeyMap.TAB;
        int withTab = keyWithTab();
        if (withTab != 0) {
            final int usual = usualFor(withTab);
            // Not down any more, or pressed anew: its release never came
            final boolean down = key != usual && (modifiers & KeyMap.modifierOf(usual)) != 0;
            if (!down || !keepsWithTab(key, withTab)) {
                release(WITH_TAB, withTab);
                withTab = 0;
                if (down) {
                    press(DEVICE, usual, (byte) 0, (byte) 0);
                }
            }
        }
        if (tab && withTab == 0 && host == KeyMap.Os.MACOS) {
            final int shortcut = (modifiers | modifiersDown()) & KeyMap.SHORTCUT;
            for (int candidate : new int[]{KeyMap.LEFT_WIN, KeyMap.LEFT_CTRL}) {
                final int usual = usualFor(candidate);
                final Held entry = held.get(usual);
                // With a second modifier it is another shortcut
                if (entry != null && entry.holders == DEVICE && shortcut == KeyMap.modifierOf(usual)) {
                    release(DEVICE, usual);
                    press(WITH_TAB, candidate, (byte) 0, (byte) 0);
                    withTab = candidate;
                    break;
                }
            }
        }
        if (withTab != 0) {
            modifiers = (byte) (modifiers & ~KeyMap.modifierOf(usualFor(withTab)));
        }
        press(DEVICE, key, flags, modifiers);
    }

    private static boolean keepsWithTab(int key, int withTab) {
        if (key == KeyMap.ESCAPE || (key >= KeyMap.LEFT && key <= KeyMap.DOWN)) {
            // They cancel the switch of apps and move in its list. Browser tabs have none, and Ctrl+arrow is a Mac's own shortcut
            return withTab == KeyMap.LEFT_WIN;
        }
        return key == KeyMap.TAB || KeyMap.modifierOf(key) == KeyboardPacket.MODIFIER_SHIFT;
    }

    void releaseDevice(int key) {
        final int withTab = keyWithTab();
        if (withTab != 0 && key == usualFor(withTab)) {
            release(WITH_TAB, withTab);
        }
        release(DEVICE, key);
    }

    /** Before a mouse button goes down: with Ctrl held a click is a right click on a Mac. */
    void onClick() {
        if (keyWithTab() == KeyMap.LEFT_CTRL) {
            release(WITH_TAB, KeyMap.LEFT_CTRL);
            press(DEVICE, usualFor(KeyMap.LEFT_CTRL), (byte) 0, (byte) 0);
        }
    }

    /** The keyboard went away. */
    void releaseDevice() {
        releaseHolder(DEVICE);
        releaseHolder(WITH_TAB);
    }

    private int keyWithTab() {
        for (Map.Entry<Integer, Held> entry : held.entrySet()) {
            if ((entry.getValue().holders & WITH_TAB) != 0) {
                return entry.getKey();
            }
        }
        return 0;
    }

    /** What a Mac gets with other keys from the modifier that is this one with Tab: Option for Alt, Command for Ctrl. */
    private static int usualFor(int withTab) {
        return withTab == KeyMap.LEFT_WIN ? KeyMap.LEFT_ALT : KeyMap.LEFT_WIN;
    }

    void tap(int key, byte flags, byte modifiers) {
        press(TYPING, key, flags, modifiers);
        release(TYPING, key);
    }

    void tap(int key) {
        tap(key, (byte) 0, (byte) 0);
    }

    /** Off, down for one key, locked, off. */
    void cycleBarModifier(int key) {
        switch (barModifier(key)) {
            case OFF:
                barModifiers.put(key, State.ONCE);
                press(BAR, key, (byte) 0, (byte) 0);
                break;
            case ONCE:
                barModifiers.put(key, State.LOCKED);
                break;
            case LOCKED:
                barModifiers.remove(key);
                release(BAR, key);
                break;
        }
        output.onBarModifiersChanged();
    }

    State barModifier(int key) {
        final State state = barModifiers.get(key);
        return state == null ? State.OFF : state;
    }

    /** Whether a key typed now is a shortcut. */
    boolean isShortcut() {
        return (modifiersDown() & KeyMap.SHORTCUT) != 0;
    }

    /** Characters as keys where there is one, else as text. */
    void type(String characters, KeyMap.Os host) {
        // A letter with its accent as one character, which every system types
        characters = Normalizer.normalize(characters, Normalizer.Form.NFC);
        if (isShortcut() && characters.codePointCount(0, characters.length()) > 1) {
            releaseBarModifiers(true); // a swiped or suggested word is no shortcut
        }
        final StringBuilder text = new StringBuilder();
        for (int i = 0; i < characters.length(); ) {
            final int character = characters.codePointAt(i);
            i += Character.charCount(character);

            final int key = KeyMap.keyFor(character, host, isShortcut());
            if (key != 0) {
                sendText(text);
                // The flag makes Windows look for the letter on its own layout, not for its place on a US one
                tap(key & 0xFF, MoonBridge.SS_KBE_FLAG_NON_NORMALIZED,
                        (key & KeyMap.WITH_SHIFT) != 0 ? KeyboardPacket.MODIFIER_SHIFT : 0);
            }
            else if (isShortcut()) {
                releaseBarModifiers(false); // no key for this shortcut
            }
            else if (!Character.isISOControl(character) && Character.getType(character) != Character.SURROGATE) {
                text.appendCodePoint(character);
                if ((modifiersDown() & KeyboardPacket.MODIFIER_SHIFT) != 0) {
                    sendText(text); // for one key only
                }
            }
        }
        sendText(text);
    }

    /** Everything up now: the focus or the stream goes away. What still waited to be typed is dropped. */
    void releaseAll() {
        final Map<Integer, Event> releases = new LinkedHashMap<>();
        for (Event event : waiting) {
            // Its press may be out already; one too many does no harm. The host tells keys apart by their flags too
            if (event.key != 0 && !event.down) {
                releases.put(event.key << 8 | (event.flags & 0xFF), event);
            }
        }
        waiting.clear();
        for (Event event : releases.values()) {
            send(event);
        }
        for (Map.Entry<Integer, Held> entry : held.entrySet()) {
            send(keyEvent(entry.getKey(), false, (byte) 0, entry.getValue().flags));
        }
        held.clear();
        if (!barModifiers.isEmpty()) {
            barModifiers.clear();
            output.onBarModifiersChanged();
        }
    }

    /** The bar closed. */
    void releaseBar() {
        releaseBarModifiers(true);
        releaseHolder(BAR);
    }

    void releaseHolder(int holder) {
        for (Integer key : new ArrayList<>(held.keySet())) {
            release(holder, key);
        }
    }

    boolean holdsAny(int holder) {
        for (Held entry : held.values()) {
            if ((entry.holders & holder) != 0) {
                return true;
            }
        }
        return false;
    }

    void onTimer() {
        timerRuns = false;
        sentInWindow = 0;
        while (!waiting.isEmpty() && sentInWindow < EVENTS_PER_WINDOW) {
            send(waiting.poll());
        }
    }

    private void releaseBarModifiers(boolean lockedToo) {
        boolean changed = false;
        for (Map.Entry<Integer, State> entry : new ArrayList<>(barModifiers.entrySet())) {
            if (lockedToo || entry.getValue() == State.ONCE) {
                barModifiers.remove(entry.getKey());
                release(BAR, entry.getKey());
                changed = true;
            }
        }
        if (changed) {
            output.onBarModifiersChanged();
        }
    }

    private int modifiersDown() {
        int modifiers = 0;
        for (Integer key : held.keySet()) {
            modifiers |= KeyMap.modifierOf(key);
        }
        return modifiers;
    }

    private void sendKey(int key, boolean down, byte modifiers, byte flags) {
        enqueue(keyEvent(key, down, (byte) (modifiers | modifiersDown()), flags));
    }

    /** Sends and empties it. */
    private void sendText(StringBuilder text) {
        if (text.length() == 0) {
            return;
        }
        final Event event = new Event();
        event.text = text.toString();
        text.setLength(0);

        // Linux hosts type the code with keys, which a held Shift would change
        final List<Integer> shifts = new ArrayList<>();
        for (Integer key : held.keySet()) {
            if (KeyMap.modifierOf(key) == KeyboardPacket.MODIFIER_SHIFT) {
                shifts.add(key);
            }
        }
        for (Integer key : shifts) {
            event.text = event.text.toUpperCase(Locale.ROOT);
            enqueue(keyEvent(key, false, (byte) 0, held.get(key).flags));
        }
        enqueue(event);
        for (Integer key : shifts) {
            enqueue(keyEvent(key, true, KeyboardPacket.MODIFIER_SHIFT, held.get(key).flags));
        }
        releaseBarModifiers(false);
    }

    private static Event keyEvent(int key, boolean down, byte modifiers, byte flags) {
        final Event event = new Event();
        event.key = key;
        event.down = down;
        event.modifiers = modifiers;
        event.flags = flags;
        return event;
    }

    private void enqueue(Event event) {
        if (waiting.isEmpty() && sentInWindow < EVENTS_PER_WINDOW) {
            send(event);
        }
        else {
            waiting.add(event);
        }
    }

    private void send(Event event) {
        sentInWindow++;
        if (!timerRuns) {
            timerRuns = true;
            output.startTimer();
        }
        if (event.key == 0) {
            output.text(event.text);
        }
        else {
            output.key(event.key, event.down, event.modifiers, event.flags);
        }
    }
}
