package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;

import com.limelight.remote_ultra.KeyMap.Os;

import org.junit.Test;

public class TextMirrorTest {
    private final FakeHost host = new FakeHost();
    private final TextMirror mirror = new TextMirror(new KeySender(host));

    private String update(String text) {
        return update(text, text.length());
    }

    private String update(String text, int cursor) {
        mirror.update(text, cursor, Os.WINDOWS);
        return host.take().replace("+8 -8", "back").replace("+25 -25", "left").replace("+27 -27", "right");
    }

    @Test
    public void composedWord_isTypedAsItGrows() {
        assertEquals("+41 -41", update("a"));
        assertEquals("+42 -42", update("ab"));
        assertEquals("the word is finished", "", update("ab"));
    }

    @Test
    public void correctedWord_isTypedAgainFromTheFirstDifference() {
        update("teh");
        assertEquals("back back +48 -48 +45 -45 +20 -20", update("the "));
    }

    @Test
    public void accentAddedToALetter_replacesIt() {
        update("cafe");
        assertEquals("back 'é'", update("café"));
    }

    @Test
    public void accentAsItsOwnCharacter_isTypedWithItsLetter() {
        update("cafe");
        assertEquals("back 'é'", update("cafe\u0301"));
    }

    @Test
    public void deletedCharacters_areBackspaces() {
        update("abc");
        assertEquals("back back", update("a"));
    }

    @Test
    public void emoji_isOneCharacter() {
        assertEquals("'😀'", update("😀"));
        assertEquals("only half of it differs", "back '😁'", update("😁"));
        assertEquals("back", update(""));
        update("👨‍👩‍👧");
        assertEquals("a family of three", "back", update(""));
    }

    @Test
    public void movedCursor_isArrows() {
        update("abc");
        assertEquals("left left", update("abc", 1));
        assertEquals("in the middle", "+58 -58", update("axbc", 2));
        assertEquals("back", update("abc", 1));
        assertEquals("right right", update("abc", 3));
    }

    @Test
    public void earlierWordCorrected_cursorReturns() {
        update("teh cat");
        update("teh cat", 3);
        assertEquals("back back +48 -48 +45 -45 right right right right", update("the cat", 7));
    }

    @Test
    public void previous_isTheStartOfTheCharacter() {
        assertEquals(1, TextMirror.previous("a😀", 3));
        assertEquals(0, TextMirror.previous("a", 1));
        assertEquals(0, TextMirror.previous("", 0));
    }
}
