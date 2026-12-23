package com.limelight.remote_ultra;

import java.text.BreakIterator;

/**
 * What the on-screen keyboard typed since the host's cursor last moved by other means, and as it is on the host. Turns
 * each change, such as a corrected word, into the keys that make it there.
 */
final class TextMirror {
    private final KeySender sender;
    private String text = "";
    private int cursor;

    TextMirror(KeySender sender) {
        this.sender = sender;
    }

    boolean isEmpty() {
        return text.isEmpty();
    }

    void update(String newText, int newCursor, KeyMap.Os host) {
        final BreakIterator oldBreaks = characters(text);
        final BreakIterator newBreaks = characters(newText);

        // Only whole characters are kept, or an accent or half an emoji would be sent alone
        int start = 0;
        final int shorter = Math.min(text.length(), newText.length());
        while (start < shorter && text.charAt(start) == newText.charAt(start)) {
            start++;
        }
        while (!oldBreaks.isBoundary(start) || !newBreaks.isBoundary(start)) {
            start--;
        }
        // Text before the cursor is typed again rather than kept, which saves moving the cursor
        int kept = 0;
        final int most = Math.min(shorter - start, text.length() - cursor);
        while (kept < most && text.charAt(text.length() - 1 - kept) == newText.charAt(newText.length() - 1 - kept)) {
            kept++;
        }
        while (!oldBreaks.isBoundary(text.length() - kept) || !newBreaks.isBoundary(newText.length() - kept)) {
            kept--;
        }

        final int oldEnd = text.length() - kept;
        final int newEnd = newText.length() - kept;
        if (start < oldEnd || start < newEnd) {
            move(oldBreaks, cursor, oldEnd);
            for (int i = count(oldBreaks, start, oldEnd); i > 0; i--) {
                sender.tap(KeyMap.BACKSPACE);
            }
            sender.type(newText.substring(start, newEnd), host);
            move(newBreaks, newEnd, newCursor);
        }
        else {
            move(newBreaks, cursor, newCursor);
        }
        text = newText;
        cursor = newCursor;
    }

    /** The start of the character that ends at this place, as people see characters: an emoji of several parts is one. */
    static int previous(String text, int end) {
        return end == 0 ? 0 : characters(text).preceding(end);
    }

    private static BreakIterator characters(String text) {
        final BreakIterator breaks = BreakIterator.getCharacterInstance();
        breaks.setText(text);
        return breaks;
    }

    private static int count(BreakIterator breaks, int from, int to) {
        int count = 0;
        for (int at = from; at < to; at = breaks.following(at)) {
            count++;
        }
        return count;
    }

    private void move(BreakIterator breaks, int from, int to) {
        for (int i = count(breaks, Math.min(from, to), Math.max(from, to)); i > 0; i--) {
            sender.tap(from < to ? KeyMap.RIGHT : KeyMap.LEFT);
        }
    }
}
