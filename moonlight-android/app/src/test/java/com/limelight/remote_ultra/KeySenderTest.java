package com.limelight.remote_ultra;

import static com.limelight.remote_ultra.KeyMap.LEFT_CTRL;
import static com.limelight.remote_ultra.KeyMap.LEFT_SHIFT;
import static com.limelight.remote_ultra.KeySender.BAR;
import static com.limelight.remote_ultra.KeySender.DEVICE;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import com.limelight.remote_ultra.KeyMap.Os;
import com.limelight.remote_ultra.KeySender.State;

import org.junit.Test;

public class KeySenderTest {
    private final FakeHost host = new FakeHost();
    private final KeySender sender = new KeySender(host);

    private void press(int holder, int key) {
        sender.press(holder, key, (byte) 0, (byte) 0);
    }

    @Test
    public void barModifier_staysForOneKey() {
        sender.cycleBarModifier(LEFT_CTRL);
        assertEquals(State.ONCE, sender.barModifier(LEFT_CTRL));
        sender.type("c", Os.WINDOWS);
        sender.type("c", Os.WINDOWS);
        assertEquals("+a2/2 +43/2 -43 -a2 +43 -43", host.take());
        assertEquals(State.OFF, sender.barModifier(LEFT_CTRL));
    }

    @Test
    public void barModifier_locksOnTheSecondTapAndEndsOnTheThird() {
        sender.cycleBarModifier(LEFT_CTRL);
        sender.cycleBarModifier(LEFT_CTRL);
        assertEquals(State.LOCKED, sender.barModifier(LEFT_CTRL));
        sender.type("c", Os.WINDOWS);
        sender.type("c", Os.WINDOWS);
        assertEquals("+a2/2 +43/2 -43 +43/2 -43", host.take());
        sender.cycleBarModifier(LEFT_CTRL);
        assertEquals("-a2", host.take());
        assertEquals(State.OFF, sender.barModifier(LEFT_CTRL));
    }

    @Test
    public void barModifier_countsForAHardwareKey() {
        sender.cycleBarModifier(LEFT_CTRL);
        press(DEVICE, 0x43);
        assertEquals("held as long as the key", "+a2/2 +43/2", host.take());
        sender.release(DEVICE, 0x43);
        assertEquals("-43 -a2", host.take());
    }

    @Test
    public void barModifiers_combine() {
        sender.cycleBarModifier(LEFT_CTRL);
        sender.cycleBarModifier(LEFT_SHIFT);
        sender.tap(KeyMap.ESCAPE);
        assertEquals("+a2/2 +a0/3 +1b/3 -1b -a2 -a0", host.take());
    }

    @Test
    public void barClosed_releasesLockedModifiersAndHeldKeys() {
        sender.cycleBarModifier(LEFT_CTRL);
        sender.cycleBarModifier(LEFT_CTRL);
        press(BAR, KeyMap.LEFT);
        press(DEVICE, 0x41);
        sender.releaseBar();
        assertEquals("the hardware key stays", "[65]", host.down.toString());
        assertEquals(State.OFF, sender.barModifier(LEFT_CTRL));
    }

    @Test
    public void releaseAll_leavesNothingDown() {
        sender.cycleBarModifier(LEFT_CTRL);
        sender.cycleBarModifier(LEFT_CTRL);
        press(DEVICE, 0x41);
        press(DEVICE, KeyMap.LEFT_ALT);
        sender.releaseAll();
        assertTrue(host.down.isEmpty());
        assertEquals(State.OFF, sender.barModifier(LEFT_CTRL));

        host.take();
        sender.release(DEVICE, 0x41);
        assertEquals("the late release of the same key", "", host.take());
    }

    @Test
    public void sameModifierOnTheBarAndTheKeyboard_isUpWhenBothAre() {
        sender.cycleBarModifier(LEFT_CTRL);
        sender.cycleBarModifier(LEFT_CTRL);
        press(DEVICE, LEFT_CTRL);
        sender.release(DEVICE, LEFT_CTRL);
        assertEquals("+a2/2", host.take());
        sender.cycleBarModifier(LEFT_CTRL);
        assertEquals("-a2", host.take());
    }

    @Test
    public void charactersWithoutAKey_goAsText() {
        sender.type("aé😀B", Os.LINUX);
        assertEquals("+41 -41 'é😀' +42/1 -42", host.take());
    }

    @Test
    public void textWithShift_isUppercaseAndTypedWithoutIt() {
        sender.cycleBarModifier(LEFT_SHIFT);
        sender.cycleBarModifier(LEFT_SHIFT);
        host.take();
        sender.type("é", Os.LINUX);
        assertEquals("-a0 'É' +a0/1", host.take());
    }

    @Test
    public void textWithCtrl_isDropped() {
        sender.cycleBarModifier(LEFT_CTRL);
        host.take();
        sender.type("é", Os.WINDOWS);
        assertEquals("-a2", host.take());
    }

    @Test
    public void controlCharacters_areDropped() {
        sender.type("\u0000\u001b\ud83d\u007f", Os.WINDOWS);
        assertEquals("", host.take());
    }

    @Test
    public void longText_isSentInPortions() {
        final StringBuilder text = new StringBuilder();
        for (int i = 0; i < 100; i++) {
            text.append('a');
        }
        sender.type(text.toString(), Os.LINUX);
        assertEquals(KeySender.EVENTS_PER_WINDOW, host.events.size());
        assertEquals(1, host.timers);
        sender.type("b", Os.LINUX);
        for (int i = 0; i < 4; i++) {
            sender.onTimer();
        }
        assertEquals(202, host.events.size());
        assertEquals("in order", "-42", host.events.get(201));

        sender.onTimer();
        host.take();
        sender.type("a", Os.LINUX);
        assertEquals("+41 -41", host.take());
    }

    @Test
    public void releaseAll_dropsWhatWaitsButNotItsReleases() {
        for (int i = 0; i < KeySender.EVENTS_PER_WINDOW - 1; i++) {
            sender.type("é", Os.LINUX);
        }
        sender.type("ab", Os.LINUX); // only the press of the first fits
        assertEquals("[65]", host.down.toString());
        sender.releaseAll();
        assertTrue(host.down.isEmpty());
        host.take();
        sender.onTimer();
        assertEquals("", host.take());
    }

    @Test
    public void wordWithLockedCtrl_isTypedWithoutIt() {
        sender.cycleBarModifier(LEFT_CTRL);
        sender.cycleBarModifier(LEFT_CTRL);
        host.take();
        sender.type("wo", Os.LINUX);
        assertEquals("-a2 +57 -57 +4f -4f", host.take());
        assertEquals(State.OFF, sender.barModifier(LEFT_CTRL));
    }

    @Test
    public void releaseHolder_leavesTheKeysOfOthers() {
        press(DEVICE, 0x41);
        press(KeySender.SOFT, LEFT_CTRL);
        assertTrue(sender.holdsAny(KeySender.SOFT));
        sender.releaseHolder(KeySender.SOFT);
        assertFalse(sender.holdsAny(KeySender.SOFT));
        assertEquals("[65]", host.down.toString());
    }
}
