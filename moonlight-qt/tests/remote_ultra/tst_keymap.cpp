#include "runner.h"

#include "remote_ultra/keymap.h"

#ifdef Q_OS_WIN32
#include <windows.h>
#endif

using Os = KeyMap::Os;

Q_DECLARE_METATYPE(KeyMap::Os)

namespace {
    struct Result
    {
        bool sent;
        SDL_Scancode scancode;
        int mod;
        bool nonNormalized;

        bool operator==(const Result& other) const
        {
            return sent == other.sent && (!sent || (scancode == other.scancode && mod == other.mod &&
                                                    nonNormalized == other.nonNormalized));
        }
    };

    Result press(KeyMap& map, SDL_Scancode scancode, int mod = 0, SDL_Keycode sym = 0, bool pressed = true,
                 bool captured = true)
    {
        SDL_Keysym key = {};
        key.scancode = scancode;
        key.sym = sym;
        key.mod = (Uint16)mod;
        bool nonNormalized = false;
        const bool sent = map.translate(key, pressed, captured, nonNormalized);
        return {sent, key.scancode, key.mod, nonNormalized};
    }

    Result release(KeyMap& map, SDL_Scancode scancode, int mod = 0, SDL_Keycode sym = 0)
    {
        return press(map, scancode, mod, sym, false);
    }

    Result sent(SDL_Scancode scancode, int mod = 0, bool nonNormalized = false)
    {
        return {true, scancode, mod, nonNormalized};
    }

    const Result swallowed = {false, SDL_SCANCODE_UNKNOWN, 0, false};
}

class TestKeyMap : public QObject
{
    Q_OBJECT

private slots:
    void hostPlatformIsParsed()
    {
        QCOMPARE(KeyMap::hostOs("windows"), Os::Windows);
        QCOMPARE(KeyMap::hostOs("macos"), Os::MacOS);
        QCOMPARE(KeyMap::hostOs("linux"), Os::Linux);
        QCOMPARE(KeyMap::hostOs(""), Os::Unknown);
        QCOMPARE(KeyMap::hostOs("beos"), Os::Unknown);
    }

    void modifiersFollowTheOsPair_data()
    {
        QTest::addColumn<Os>("client");
        QTest::addColumn<Os>("host");
        QTest::addColumn<int>("leftCtrl");
        QTest::addColumn<int>("leftGui");
        QTest::addColumn<int>("rightGui");

        const int lctrl = SDL_SCANCODE_LCTRL, rctrl = SDL_SCANCODE_RCTRL;
        const int lgui = SDL_SCANCODE_LGUI, rgui = SDL_SCANCODE_RGUI;
        QTest::newRow("windows-windows") << Os::Windows << Os::Windows << lctrl << lgui << rgui;
        QTest::newRow("windows-macos") << Os::Windows << Os::MacOS << lgui << lctrl << lctrl;
        QTest::newRow("windows-linux") << Os::Windows << Os::Linux << lctrl << lgui << rgui;
        QTest::newRow("macos-windows") << Os::MacOS << Os::Windows << lctrl << rctrl << rgui;
        QTest::newRow("macos-macos") << Os::MacOS << Os::MacOS << lctrl << lgui << rgui;
        QTest::newRow("macos-linux") << Os::MacOS << Os::Linux << lctrl << rctrl << rgui;
        QTest::newRow("linux-windows") << Os::Linux << Os::Windows << lctrl << lgui << rgui;
        QTest::newRow("linux-macos") << Os::Linux << Os::MacOS << lgui << lctrl << lctrl;
        QTest::newRow("linux-linux") << Os::Linux << Os::Linux << lctrl << lgui << rgui;
        QTest::newRow("windows-stock") << Os::Windows << Os::Unknown << lctrl << lgui << rgui;
        QTest::newRow("macos-stock") << Os::MacOS << Os::Unknown << lctrl << lgui << rgui;
        QTest::newRow("linux-stock") << Os::Linux << Os::Unknown << lctrl << lgui << rgui;
    }

    void modifiersFollowTheOsPair()
    {
        QFETCH(Os, client);
        QFETCH(Os, host);
        QFETCH(int, leftCtrl);
        QFETCH(int, leftGui);
        QFETCH(int, rightGui);

        const QHash<int, int> modOf = {{SDL_SCANCODE_LCTRL, KMOD_LCTRL}, {SDL_SCANCODE_RCTRL, KMOD_RCTRL},
                                       {SDL_SCANCODE_LGUI, KMOD_LGUI}, {SDL_SCANCODE_RGUI, KMOD_RGUI}};
        const QList<QPair<int, int>> keys = {{SDL_SCANCODE_LCTRL, leftCtrl}, {SDL_SCANCODE_LGUI, leftGui},
                                             {SDL_SCANCODE_RGUI, rightGui},
                                             {SDL_SCANCODE_RCTRL, SDL_SCANCODE_RCTRL}};
        // Only a host this client knows can turn characters on, so a stock host ignores both settings
        KeyMap map(client, host, true, host == Os::Unknown);
        for (const auto& key : keys) {
            const auto physical = (SDL_Scancode)key.first;
            const auto mapped = (SDL_Scancode)key.second;
            QCOMPARE(press(map, physical, modOf[physical]), sent(mapped, modOf[mapped]));
            // The modifiers of the next key must agree with the modifier key that was sent
            QCOMPARE(press(map, SDL_SCANCODE_C, modOf[physical] | KMOD_LSHIFT, SDLK_c),
                     sent(SDL_SCANCODE_C, modOf[mapped] | KMOD_LSHIFT));
            QCOMPARE(release(map, physical), sent(mapped));
        }
        for (SDL_Scancode same : {SDL_SCANCODE_LALT, SDL_SCANCODE_RALT, SDL_SCANCODE_LSHIFT,
                                  SDL_SCANCODE_INTERNATIONAL1, SDL_SCANCODE_KP_COMMA}) {
            QCOMPARE(press(map, same), sent(same));
        }
        QVERIFY(!map.acceptsText());
    }

    void settingOffKeepsTheModifiers()
    {
        KeyMap toMac(Os::Windows, Os::MacOS, false, false);
        QCOMPARE(press(toMac, SDL_SCANCODE_LCTRL, KMOD_LCTRL), sent(SDL_SCANCODE_LCTRL, KMOD_LCTRL));
        KeyMap fromMac(Os::MacOS, Os::Windows, false, false);
        QCOMPARE(press(fromMac, SDL_SCANCODE_LGUI, KMOD_LGUI), sent(SDL_SCANCODE_LGUI, KMOD_LGUI));
    }

    void ctrlAndGuiTogetherSwapOnAMacHost()
    {
        KeyMap map(Os::Windows, Os::MacOS, true, false);
        QCOMPARE(press(map, SDL_SCANCODE_F, KMOD_LCTRL | KMOD_LGUI, SDLK_f),
                 sent(SDL_SCANCODE_F, KMOD_LGUI | KMOD_LCTRL));
        QCOMPARE(press(map, SDL_SCANCODE_F, KMOD_RCTRL | KMOD_LGUI, SDLK_f),
                 sent(SDL_SCANCODE_F, KMOD_RCTRL | KMOD_LCTRL));
    }

    void uncapturedGuiKeysStayLocal()
    {
        for (Os host : {Os::Unknown, Os::Windows, Os::MacOS}) {
            KeyMap map(Os::Windows, host, true, false);
            QCOMPARE(press(map, SDL_SCANCODE_LGUI, KMOD_LGUI, 0, true, false), swallowed);
            QCOMPARE(press(map, SDL_SCANCODE_RGUI, KMOD_RGUI, 0, true, false), swallowed);
            QCOMPARE(press(map, SDL_SCANCODE_E, KMOD_LGUI, SDLK_e, true, false), sent(SDL_SCANCODE_E));
        }
    }

    void guiKeyHeldWhenCaptureEndsIsReleased()
    {
        KeyMap map(Os::Windows, Os::Windows, true, false);
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, KMOD_LGUI), sent(SDL_SCANCODE_LGUI, KMOD_LGUI));
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, 0, 0, false, false), sent(SDL_SCANCODE_LGUI));
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, 0, 0, false, false), swallowed);
    }

    void missedGuiReleaseDoesNotLeakTheNextOne()
    {
        KeyMap map(Os::Windows, Os::Windows, true, false);
        press(map, SDL_SCANCODE_LGUI, KMOD_LGUI);
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, KMOD_LGUI, 0, true, false), swallowed);
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, 0, 0, false, false), swallowed);
    }

    void uncapturedCtrlStillBecomesCommand()
    {
        KeyMap map(Os::Windows, Os::MacOS, true, false);
        QCOMPARE(press(map, SDL_SCANCODE_LCTRL, KMOD_LCTRL, 0, true, false),
                 sent(SDL_SCANCODE_LGUI, KMOD_LGUI));
        QCOMPARE(press(map, SDL_SCANCODE_C, KMOD_LCTRL | KMOD_LGUI, SDLK_c, true, false),
                 sent(SDL_SCANCODE_C, KMOD_LGUI));
    }

    void uncapturedLeftCommandStillBecomesCtrl()
    {
        KeyMap map(Os::MacOS, Os::Windows, true, false);
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, KMOD_LGUI, 0, true, false),
                 sent(SDL_SCANCODE_RCTRL, KMOD_RCTRL));
        QCOMPARE(press(map, SDL_SCANCODE_RGUI, KMOD_RGUI, 0, true, false), swallowed);
        QCOMPARE(press(map, SDL_SCANCODE_C, KMOD_LGUI | KMOD_RGUI, SDLK_c, true, false),
                 sent(SDL_SCANCODE_C, KMOD_RCTRL));
    }

    void uncapturedCommandReachesAMacFromAMac()
    {
        KeyMap map(Os::MacOS, Os::MacOS, true, false);
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, KMOD_LGUI, 0, true, false), sent(SDL_SCANCODE_LGUI, KMOD_LGUI));
        QCOMPARE(press(map, SDL_SCANCODE_C, KMOD_LGUI, SDLK_c, true, false), sent(SDL_SCANCODE_C, KMOD_LGUI));
        QCOMPARE(press(map, SDL_SCANCODE_LGUI, 0, 0, false, false), sent(SDL_SCANCODE_LGUI));
        QCOMPARE(press(map, SDL_SCANCODE_RGUI, KMOD_RGUI, 0, true, false), sent(SDL_SCANCODE_RGUI, KMOD_RGUI));
    }

    void charactersNeedAWindowsOrMacHost()
    {
        QVERIFY(KeyMap(Os::Linux, Os::Windows, true, true).sendsCharacters());
        QVERIFY(KeyMap(Os::Linux, Os::MacOS, true, true).sendsCharacters());
        QVERIFY(!KeyMap(Os::Windows, Os::Linux, true, true).sendsCharacters());
        QVERIFY(!KeyMap(Os::Windows, Os::Unknown, true, true).sendsCharacters());
        QVERIFY(!KeyMap(Os::Windows, Os::Windows, true, false).sendsCharacters());
    }

    void printableKeysTravelAsText()
    {
        KeyMap map(Os::Windows, Os::Windows, true, true);
        for (SDL_Scancode key : {SDL_SCANCODE_A, SDL_SCANCODE_0, SDL_SCANCODE_SPACE, SDL_SCANCODE_SLASH,
                                 SDL_SCANCODE_NONUSBACKSLASH, SDL_SCANCODE_INTERNATIONAL1,
                                 SDL_SCANCODE_KP_COMMA, SDL_SCANCODE_KP_PLUS}) {
            QCOMPARE(press(map, key, KMOD_LSHIFT), swallowed);
            QVERIFY(map.acceptsText());
            QCOMPARE(release(map, key), swallowed);
        }
        for (SDL_Scancode key : {SDL_SCANCODE_RETURN, SDL_SCANCODE_TAB, SDL_SCANCODE_BACKSPACE,
                                 SDL_SCANCODE_ESCAPE, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_F1,
                                 SDL_SCANCODE_LEFT, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_LCTRL}) {
            QCOMPARE(press(map, key), sent(key));
        }
    }

    void keypadIsTextOnlyWhenItTypes_data()
    {
        QTest::addColumn<Os>("client");
        QTest::addColumn<int>("mod");
        QTest::addColumn<bool>("text");
        QTest::newRow("windows, num lock") << Os::Windows << int(KMOD_NUM) << true;
        QTest::newRow("windows, num lock and shift") << Os::Windows << int(KMOD_NUM | KMOD_LSHIFT) << false;
        QTest::newRow("windows, shift") << Os::Windows << int(KMOD_LSHIFT) << false;
        QTest::newRow("windows, none") << Os::Windows << 0 << false;
        QTest::newRow("linux, num lock") << Os::Linux << int(KMOD_NUM) << true;
        QTest::newRow("linux, num lock and shift") << Os::Linux << int(KMOD_NUM | KMOD_LSHIFT) << false;
        QTest::newRow("linux, shift") << Os::Linux << int(KMOD_LSHIFT) << true;
        QTest::newRow("macos, none") << Os::MacOS << 0 << true;
    }

    void keypadIsTextOnlyWhenItTypes()
    {
        QFETCH(Os, client);
        QFETCH(int, mod);
        QFETCH(bool, text);
        KeyMap map(client, Os::Windows, true, true);
        QCOMPARE(press(map, SDL_SCANCODE_KP_7, mod), text ? swallowed : sent(SDL_SCANCODE_KP_7, mod));
    }

    void shortcutsUseThePrintedLetter()
    {
        // Ctrl+Z on a French keyboard, whose Z is where W is on a US one
        KeyMap map(Os::Windows, Os::Windows, true, true);
        QCOMPARE(press(map, SDL_SCANCODE_W, KMOD_LCTRL, SDLK_z), sent(SDL_SCANCODE_Z, KMOD_LCTRL, true));
        QVERIFY(!map.acceptsText());
        // Ctrl is up already, the letter must still be released as it was pressed
        QCOMPARE(release(map, SDL_SCANCODE_W, 0, SDLK_z), sent(SDL_SCANCODE_Z, 0, true));
    }

    void shortcutsWithoutALatinLetterUseThePosition()
    {
        KeyMap map(Os::Windows, Os::Windows, true, true);
        QCOMPARE(press(map, SDL_SCANCODE_C, KMOD_LCTRL, 0x441), sent(SDL_SCANCODE_C, KMOD_LCTRL));
        QCOMPARE(press(map, SDL_SCANCODE_1, KMOD_LCTRL, SDLK_1), sent(SDL_SCANCODE_1, KMOD_LCTRL));
    }

    void commandShortcutsCombineBothMappings()
    {
        KeyMap map(Os::MacOS, Os::Windows, true, true);
        QCOMPARE(press(map, SDL_SCANCODE_W, KMOD_LGUI, SDLK_z), sent(SDL_SCANCODE_Z, KMOD_RCTRL, true));
        QVERIFY(!map.acceptsText());
    }

    void swallowedKeyIsNotReleasedWhenCtrlGoesDownMeanwhile()
    {
        KeyMap map(Os::Windows, Os::Windows, true, true);
        QCOMPARE(press(map, SDL_SCANCODE_A, 0, SDLK_a), swallowed);
        QCOMPARE(release(map, SDL_SCANCODE_A, KMOD_LCTRL, SDLK_a), swallowed);
    }

    void releasingAModifierDoesNotTurnTextOn_data()
    {
        QTest::addColumn<int>("modifier");
        QTest::addColumn<int>("mod");
        QTest::addColumn<int>("key");
        QTest::newRow("Ctrl+Z with Z still held") << int(SDL_SCANCODE_LCTRL) << int(KMOD_LCTRL) << int(SDL_SCANCODE_Z);
        QTest::newRow("Alt code") << int(SDL_SCANCODE_LALT) << int(KMOD_LALT | KMOD_NUM) << int(SDL_SCANCODE_KP_1);
    }

    void releasingAModifierDoesNotTurnTextOn()
    {
        QFETCH(int, modifier);
        QFETCH(int, mod);
        QFETCH(int, key);
        KeyMap map(Os::Windows, Os::Windows, true, true);
        press(map, (SDL_Scancode)modifier, mod);
        press(map, (SDL_Scancode)key, mod);
        release(map, (SDL_Scancode)modifier);
        QVERIFY(!map.acceptsText());
    }

    void typingAfterAShortcutIsText()
    {
        KeyMap map(Os::Windows, Os::Windows, true, true);
        press(map, SDL_SCANCODE_LCTRL, KMOD_LCTRL);
        release(map, SDL_SCANCODE_LCTRL);
        press(map, SDL_SCANCODE_A, 0, SDLK_a);
        QVERIFY(map.acceptsText());
    }

    void altGrIsHeldBack()
    {
        KeyMap map(Os::Windows, Os::Windows, true, true);
        QCOMPARE(press(map, SDL_SCANCODE_RALT, KMOD_RALT), swallowed);
        QCOMPARE(press(map, SDL_SCANCODE_Q, KMOD_RALT, SDLK_q), swallowed);
        QVERIFY(map.acceptsText());
        QCOMPARE(press(map, SDL_SCANCODE_F4, KMOD_RALT), sent(SDL_SCANCODE_F4, KMOD_RALT));
        QCOMPARE(release(map, SDL_SCANCODE_RALT), swallowed);
    }

#ifdef Q_OS_WIN32
    void windowsMakesCharactersWithACapturedAltGr()
    {
        KeyMap map(Os::Windows, Os::Windows, true, true);
        press(map, SDL_SCANCODE_RALT, KMOD_RALT);
        QVERIFY(GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) < 0);
        release(map, SDL_SCANCODE_RALT);
        QVERIFY(GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0);
    }

    void altGrHeldAtTheEndOfAStreamIsReleased()
    {
        {
            KeyMap map(Os::Windows, Os::Windows, true, true);
            press(map, SDL_SCANCODE_RALT, KMOD_RALT);
        }
        QVERIFY(GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0);
    }
#endif

    void linuxAltGrTravelsAsAlt()
    {
        KeyMap map(Os::Linux, Os::Windows, true, true);
        QCOMPARE(press(map, SDL_SCANCODE_RALT, KMOD_MODE), swallowed);
        const Result f4 = press(map, SDL_SCANCODE_F4, KMOD_MODE);
        QVERIFY(f4.sent && (f4.mod & KMOD_ALT));
    }

    void leftAltIsAShortcutExceptOnAMac()
    {
        KeyMap windows(Os::Windows, Os::Windows, true, true);
        QCOMPARE(press(windows, SDL_SCANCODE_LALT, KMOD_LALT), sent(SDL_SCANCODE_LALT, KMOD_LALT));
        QCOMPARE(press(windows, SDL_SCANCODE_F, KMOD_LALT, SDLK_f), sent(SDL_SCANCODE_F, KMOD_LALT, true));
        QVERIFY(!windows.acceptsText());

        KeyMap mac(Os::MacOS, Os::Windows, true, true);
        QCOMPARE(press(mac, SDL_SCANCODE_LALT, KMOD_LALT), swallowed);
        QCOMPARE(press(mac, SDL_SCANCODE_E, KMOD_LALT, SDLK_e), swallowed);
        QVERIFY(mac.acceptsText());
        QCOMPARE(press(mac, SDL_SCANCODE_LEFT, KMOD_LALT), sent(SDL_SCANCODE_LEFT, KMOD_LALT));
    }
};

REGISTER_TEST(TestKeyMap)

#include "tst_keymap.moc"
