package com.limelight.remote_ultra;

import com.limelight.nvstream.input.KeyboardPacket;

/**
 * Which key the host must get: Windows virtual key codes, without the protocol's 0x80 prefix. Same rules as the desktop
 * client's keymap.cpp for a client that is not a Mac.
 */
final class KeyMap {
    enum Os {
        UNKNOWN, // a stock host: its keys are left alone
        WINDOWS,
        MACOS,
        LINUX,
    }

    static final int BACKSPACE = 0x08, TAB = 0x09, ENTER = 0x0D, ESCAPE = 0x1B, SPACE = 0x20, DELETE = 0x2E;
    static final int LEFT = 0x25, UP = 0x26, RIGHT = 0x27, DOWN = 0x28;
    static final int F1 = 0x70;
    static final int LEFT_WIN = 0x5B, RIGHT_WIN = 0x5C;
    static final int LEFT_SHIFT = 0xA0, RIGHT_SHIFT = 0xA1, LEFT_CTRL = 0xA2, RIGHT_CTRL = 0xA3, LEFT_ALT = 0xA4, RIGHT_ALT = 0xA5;

    /** In the result of {@link #keyFor}: the key types the character with Shift. */
    static final int WITH_SHIFT = 0x100;

    /** The modifiers that make a shortcut of a key instead of a character. */
    static final int SHORTCUT = KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_ALT | KeyboardPacket.MODIFIER_META;

    // The US layout, which the host's key codes mean
    private static final String SYMBOLS = ";=,-./`[\\]'";
    private static final String SHIFTED_SYMBOLS = ":+<_>?~{|}\"";
    private static final int[] SYMBOL_KEYS = {0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF, 0xC0, 0xDB, 0xDC, 0xDD, 0xDE};
    private static final String SHIFTED_DIGITS = ")!@#$%^&*(";

    private KeyMap() {}

    /** @param platform the RemoteUltraPlatform element of the host's serverinfo, null on a stock host */
    static Os hostOs(String platform) {
        if ("windows".equals(platform)) {
            return Os.WINDOWS;
        }
        if ("macos".equals(platform)) {
            return Os.MACOS;
        }
        if ("linux".equals(platform)) {
            return Os.LINUX;
        }
        return Os.UNKNOWN;
    }

    /** Keys that Android gives the same key code as another one, or none; by the kernel's scan code. 0: not one of them. */
    static int fromScanCode(int scanCode) {
        switch (scanCode) {
            case 86: // KEY_102ND, "\ |" on ABNT2
                return 0xE2;
            case 89: // KEY_RO, "/ ?" on ABNT2
                return 0xC1;
            case 121: // KEY_KPCOMMA, "." of the ABNT2 number pad
                return 0xC2;
            case 96: // KEY_KPENTER, which upstream would send as text
                return ENTER;
            default:
                return 0;
        }
    }

    /** On a Mac the left Ctrl makes the shortcuts, so it is Command there. The right one stays, so that terminals keep Ctrl+C. */
    static int swapForHost(int key, Os host) {
        if (host == Os.MACOS) {
            if (key == LEFT_CTRL) {
                return LEFT_WIN;
            }
            if (key == LEFT_WIN || key == RIGHT_WIN) {
                return LEFT_CTRL;
            }
        }
        return key;
    }

    /** The same swap for the modifiers of another key. A Ctrl of unknown side is a left one. */
    static byte swapForHost(byte modifiers, boolean leftCtrl, boolean rightCtrl, Os host) {
        if (host != Os.MACOS) {
            return modifiers;
        }
        final boolean ctrl = (modifiers & KeyboardPacket.MODIFIER_CTRL) != 0;
        final boolean meta = (modifiers & KeyboardPacket.MODIFIER_META) != 0;
        int swapped = modifiers & ~(KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_META);
        if (ctrl && (leftCtrl || !rightCtrl)) {
            swapped |= KeyboardPacket.MODIFIER_META;
        }
        if (meta || (ctrl && rightCtrl)) {
            swapped |= KeyboardPacket.MODIFIER_CTRL;
        }
        return (byte) swapped;
    }

    /** The PACKET flag of a modifier key, 0 for every other key. */
    static int modifierOf(int key) {
        switch (key) {
            case LEFT_SHIFT:
            case RIGHT_SHIFT:
                return KeyboardPacket.MODIFIER_SHIFT;
            case LEFT_CTRL:
            case RIGHT_CTRL:
                return KeyboardPacket.MODIFIER_CTRL;
            case LEFT_ALT:
            case RIGHT_ALT:
                return KeyboardPacket.MODIFIER_ALT;
            case LEFT_WIN:
            case RIGHT_WIN:
                return KeyboardPacket.MODIFIER_META;
            default:
                return 0;
        }
    }

    /**
     * The key that types a character, perhaps {@link #WITH_SHIFT}. 0: it must go as text.
     * @param shortcut a modifier is down that makes text useless, so every key there is will do
     */
    static int keyFor(int character, Os host, boolean shortcut) {
        if (character >= 'a' && character <= 'z') {
            return character - 'a' + 'A';
        }
        if (character >= 'A' && character <= 'Z') {
            return character | WITH_SHIFT;
        }
        if (character >= '0' && character <= '9') {
            return character;
        }
        switch (character) {
            case ' ':
                return SPACE;
            case '\n':
                return ENTER;
            case '\t':
                return TAB;
            default:
                break;
        }

        // Where the symbols are depends on the host's layout, which we don't know. Windows and macOS type text exactly;
        // Linux types it as Ctrl+Shift+U codes, which many apps ignore, and a stock host may be any of them.
        if (!shortcut && (host == Os.WINDOWS || host == Os.MACOS)) {
            return 0;
        }
        int index = SYMBOLS.indexOf(character);
        if (index >= 0) {
            return SYMBOL_KEYS[index];
        }
        index = SHIFTED_SYMBOLS.indexOf(character);
        if (index >= 0) {
            return SYMBOL_KEYS[index] | WITH_SHIFT;
        }
        index = SHIFTED_DIGITS.indexOf(character);
        return index >= 0 ? ('0' + index) | WITH_SHIFT : 0;
    }
}
