package com.limelight.remote_ultra;

import static com.limelight.remote_ultra.KeyMap.LEFT_CTRL;
import static com.limelight.remote_ultra.KeyMap.LEFT_SHIFT;
import static com.limelight.remote_ultra.KeySender.BAR;
import static com.limelight.remote_ultra.KeySender.DEVICE;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import com.limelight.nvstream.input.KeyboardPacket;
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

    // Alt+Tab and Ctrl+Tab for a Mac: {what Alt or the left Ctrl is there, its modifier, the key it is with Tab, its modifier}
    private static final int[][] WITH_TAB = {
            {KeyMap.LEFT_ALT, KeyboardPacket.MODIFIER_ALT, KeyMap.LEFT_WIN, KeyboardPacket.MODIFIER_META},
            {KeyMap.LEFT_WIN, KeyboardPacket.MODIFIER_META, LEFT_CTRL, KeyboardPacket.MODIFIER_CTRL},
    };

    private void pressDevice(int key, int modifiers) {
        sender.pressDevice(key, (byte) 0, (byte) modifiers, Os.MACOS);
    }

    private static String hex(String format, int... values) {
        final Object[] arguments = new Object[values.length];
        for (int i = 0; i < values.length; i++) {
            arguments[i] = values[i];
        }
        return String.format(format, arguments);
    }

    @Test
    public void tabOnAMac_changesTheModifierUntilItIsUp() {
        for (int[] row : WITH_TAB) {
            pressDevice(row[0], row[1]);
            pressDevice(KeyMap.TAB, row[1]);
            sender.releaseDevice(KeyMap.TAB);
            pressDevice(LEFT_SHIFT, row[1] | 1);
            pressDevice(KeyMap.TAB, row[1] | 1);
            sender.releaseDevice(KeyMap.TAB);
            sender.releaseDevice(LEFT_SHIFT);
            sender.releaseDevice(row[0]);
            assertEquals(hex("+%x/%d -%x +%x/%d +9/%d -9 +a0/%d +9/%d -9 -a0 -%x",
                    row[0], row[1], row[0], row[2], row[3], row[3], row[3] | 1, row[3] | 1, row[2]), host.take());
            assertTrue(host.down.isEmpty());
        }
    }

    @Test
    public void anotherKeyAfterTab_getsItsUsualModifier() {
        for (int[] row : WITH_TAB) {
            pressDevice(row[0], row[1]);
            pressDevice(KeyMap.TAB, row[1]);
            sender.releaseDevice(KeyMap.TAB);
            host.take();
            pressDevice(0x43, row[1]);
            sender.releaseDevice(0x43);
            sender.releaseDevice(row[0]);
            assertEquals(hex("-%x +%x/%d +43/%d -43 -%x", row[2], row[0], row[1], row[1], row[0]), host.take());
        }
    }

    @Test
    public void escAndArrowsAfterTab_keepTheModifierOfAnAppSwitch() {
        for (int[] row : WITH_TAB) {
            for (int key : new int[]{KeyMap.ESCAPE, KeyMap.LEFT, KeyMap.UP, KeyMap.RIGHT, KeyMap.DOWN}) {
                for (int shift : new int[]{0, KeyboardPacket.MODIFIER_SHIFT}) {
                    pressDevice(row[0], row[1]);
                    pressDevice(KeyMap.TAB, row[1]);
                    sender.releaseDevice(KeyMap.TAB);
                    host.take();
                    pressDevice(key, row[1] | shift);
                    sender.releaseDevice(key);
                    sender.releaseDevice(row[0]);
                    assertEquals(row[2] == KeyMap.LEFT_WIN
                            ? hex("+%x/%d -%x -%x", key, row[3] | shift, key, row[2])
                            : hex("-%x +%x/%d +%x/%d -%x -%x", row[2], row[0], row[1], key, row[1] | shift, key, row[0]), host.take());
                    sender.onTimer(); // or the next keys would wait
                }
            }
        }
    }

    @Test
    public void click_swapsBackAfterABrowserTabOnly() {
        for (int[] row : WITH_TAB) {
            pressDevice(row[0], row[1]);
            pressDevice(KeyMap.TAB, row[1]);
            sender.releaseDevice(KeyMap.TAB);
            host.take();
            sender.onClick();
            assertEquals(row[2] == LEFT_CTRL ? hex("-%x +%x/%d", row[2], row[0], row[1]) : "", host.take());
            sender.releaseDevice(row[0]);
            assertTrue(host.down.isEmpty());
        }
    }

    @Test
    public void missedReleaseOfTheModifierWithTab_leavesNothingDown() {
        for (int next : new int[]{0x43, KeyMap.TAB}) {
            pressDevice(KeyMap.LEFT_ALT, KeyboardPacket.MODIFIER_ALT);
            pressDevice(KeyMap.TAB, KeyboardPacket.MODIFIER_ALT);
            sender.releaseDevice(KeyMap.TAB);
            pressDevice(next, 0);
            sender.releaseDevice(next);
            assertTrue(host.down.isEmpty());
        }
    }

    @Test
    public void modifierWithTab_isUpWhenTheKeyboardOrTheFocusGoes() {
        for (Runnable gone : new Runnable[]{sender::releaseDevice, sender::releaseAll}) {
            pressDevice(KeyMap.LEFT_ALT, KeyboardPacket.MODIFIER_ALT);
            pressDevice(KeyMap.TAB, KeyboardPacket.MODIFIER_ALT);
            gone.run();
            assertTrue(host.down.isEmpty());
            host.take();
            sender.releaseDevice(KeyMap.LEFT_ALT);
            assertEquals("", host.take());
        }
    }

    @Test
    public void tabWithTwoModifiersOrOnAnotherHost_keepsThem() {
        for (Os os : Os.values()) {
            sender.pressDevice(KeyMap.LEFT_ALT, (byte) 0, KeyboardPacket.MODIFIER_ALT, os);
            int modifiers = KeyboardPacket.MODIFIER_ALT;
            if (os == Os.MACOS) {
                pressDevice(KeyMap.LEFT_WIN, modifiers |= KeyboardPacket.MODIFIER_META);
            }
            host.take();
            sender.pressDevice(KeyMap.TAB, (byte) 0, (byte) modifiers, os);
            assertEquals("+9/" + modifiers, host.take());
            sender.releaseAll();
        }
    }
}
