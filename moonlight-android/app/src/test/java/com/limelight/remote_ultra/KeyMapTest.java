package com.limelight.remote_ultra;

import static com.limelight.nvstream.input.KeyboardPacket.MODIFIER_ALT;
import static com.limelight.nvstream.input.KeyboardPacket.MODIFIER_CTRL;
import static com.limelight.nvstream.input.KeyboardPacket.MODIFIER_META;
import static com.limelight.nvstream.input.KeyboardPacket.MODIFIER_SHIFT;
import static com.limelight.remote_ultra.KeyMap.LEFT_CTRL;
import static com.limelight.remote_ultra.KeyMap.LEFT_WIN;
import static com.limelight.remote_ultra.KeyMap.RIGHT_CTRL;
import static com.limelight.remote_ultra.KeyMap.RIGHT_WIN;
import static com.limelight.remote_ultra.KeyMap.WITH_SHIFT;
import static org.junit.Assert.assertEquals;

import com.limelight.remote_ultra.KeyMap.Os;

import org.junit.Test;

/** The cases of the desktop's tst_keymap.cpp for a client that is not a Mac, under the same names, then our own. */
public class KeyMapTest {
    @Test
    public void hostPlatformIsParsed() {
        assertEquals(Os.WINDOWS, KeyMap.hostOs("windows"));
        assertEquals(Os.MACOS, KeyMap.hostOs("macos"));
        assertEquals(Os.LINUX, KeyMap.hostOs("linux"));
        assertEquals(Os.UNKNOWN, KeyMap.hostOs(""));
        assertEquals(Os.UNKNOWN, KeyMap.hostOs(null));
        assertEquals(Os.UNKNOWN, KeyMap.hostOs("beos"));
    }

    @Test
    public void modifiersFollowTheOsPair() {
        for (Os host : Os.values()) {
            final boolean mac = host == Os.MACOS;
            assertEquals(mac ? LEFT_WIN : LEFT_CTRL, KeyMap.swapForHost(LEFT_CTRL, host));
            assertEquals(mac ? LEFT_CTRL : LEFT_WIN, KeyMap.swapForHost(LEFT_WIN, host));
            assertEquals(mac ? LEFT_CTRL : RIGHT_WIN, KeyMap.swapForHost(RIGHT_WIN, host));
            assertEquals(RIGHT_CTRL, KeyMap.swapForHost(RIGHT_CTRL, host));
            for (int same : new int[]{KeyMap.LEFT_ALT, KeyMap.RIGHT_ALT, KeyMap.LEFT_SHIFT, 0xC1, 0xC2}) {
                assertEquals(same, KeyMap.swapForHost(same, host));
            }

            // The modifiers of the next key must agree with the modifier key that was sent
            assertEquals((mac ? MODIFIER_META : MODIFIER_CTRL) | MODIFIER_SHIFT, swap(MODIFIER_CTRL | MODIFIER_SHIFT, true, false, host));
            assertEquals((mac ? MODIFIER_CTRL : MODIFIER_META) | MODIFIER_SHIFT, swap(MODIFIER_META | MODIFIER_SHIFT, false, false, host));
            assertEquals(MODIFIER_CTRL | MODIFIER_SHIFT, swap(MODIFIER_CTRL | MODIFIER_SHIFT, false, true, host));
        }
    }

    @Test
    public void ctrlAndGuiTogetherSwapOnAMacHost() {
        assertEquals(MODIFIER_CTRL | MODIFIER_META, swap(MODIFIER_CTRL | MODIFIER_META, true, false, Os.MACOS));
        assertEquals(MODIFIER_CTRL, swap(MODIFIER_CTRL | MODIFIER_META, false, true, Os.MACOS));
    }

    @Test
    public void ctrlOfUnknownSideIsALeftOne() {
        assertEquals(MODIFIER_META | MODIFIER_ALT, swap(MODIFIER_CTRL | MODIFIER_ALT, false, false, Os.MACOS));
    }

    @Test
    public void abnt2KeysGoByScanCode() {
        assertEquals(0xC1, KeyMap.fromScanCode(89));
        assertEquals(0xC2, KeyMap.fromScanCode(121));
        assertEquals(0xE2, KeyMap.fromScanCode(86));
        assertEquals("the key that is \"] }\" on ABNT2", 0, KeyMap.fromScanCode(43));
        assertEquals("no scan code", 0, KeyMap.fromScanCode(0));
    }

    @Test
    public void lettersAndDigitsAreKeysOnEveryHost() {
        for (Os host : Os.values()) {
            assertEquals('A', KeyMap.keyFor('a', host, false));
            assertEquals('Z' | WITH_SHIFT, KeyMap.keyFor('Z', host, false));
            assertEquals('7', KeyMap.keyFor('7', host, false));
            assertEquals(KeyMap.SPACE, KeyMap.keyFor(' ', host, false));
            assertEquals(KeyMap.ENTER, KeyMap.keyFor('\n', host, false));
        }
    }

    @Test
    public void symbolsAreKeysWhereTextIsNotReliable() {
        final String symbols = ";:=+,<-_.>/?`~[{\\|]}'\")!@#$%^&*(";
        final int[] keys = {0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF, 0xC0, 0xDB, 0xDC, 0xDD, 0xDE};
        for (Os host : new Os[]{Os.LINUX, Os.UNKNOWN}) {
            for (int i = 0; i < keys.length; i++) {
                assertEquals(keys[i], KeyMap.keyFor(symbols.charAt(2 * i), host, false));
                assertEquals(keys[i] | WITH_SHIFT, KeyMap.keyFor(symbols.charAt(2 * i + 1), host, false));
            }
            for (int i = 0; i < 10; i++) {
                assertEquals(('0' + i) | WITH_SHIFT, KeyMap.keyFor(symbols.charAt(22 + i), host, false));
            }
        }
        for (Os host : new Os[]{Os.WINDOWS, Os.MACOS}) {
            for (char symbol : symbols.toCharArray()) {
                assertEquals(0, KeyMap.keyFor(symbol, host, false));
            }
            assertEquals("Ctrl+/", 0xBF, KeyMap.keyFor('/', host, true));
        }
    }

    @Test
    public void whatNoUsKeyTypesIsText() {
        for (Os host : Os.values()) {
            assertEquals(0, KeyMap.keyFor('é', host, false));
            assertEquals(0, KeyMap.keyFor('ç', host, true));
            assertEquals(0, KeyMap.keyFor(0x1F600, host, false));
        }
    }

    private static int swap(int modifiers, boolean leftCtrl, boolean rightCtrl, Os host) {
        return KeyMap.swapForHost((byte) modifiers, leftCtrl, rightCtrl, host);
    }
}
