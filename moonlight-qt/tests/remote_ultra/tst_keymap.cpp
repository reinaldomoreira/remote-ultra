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
        QList<KeyMap::ModifierKey> modifiers;
        const bool sent = map.translate(key, pressed, captured, nonNormalized, modifiers);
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

    // Everything the host gets for one key: "+LAlt/4" is the left Alt down, with the modifiers 1 Shift, 2 Ctrl, 4 Alt, 8 Meta
    QString described(const QList<KeyMap::ModifierKey>& keys)
    {
        static const QHash<int, QString> names = {
            {SDL_SCANCODE_LCTRL, "LCtrl"}, {SDL_SCANCODE_RCTRL, "RCtrl"}, {SDL_SCANCODE_LALT, "LAlt"},
            {SDL_SCANCODE_LGUI, "LGui"}, {SDL_SCANCODE_LSHIFT, "LShift"}, {SDL_SCANCODE_TAB, "Tab"}, {SDL_SCANCODE_C, "C"},
            {SDL_SCANCODE_ESCAPE, "Esc"}, {SDL_SCANCODE_LEFT, "Left"}, {SDL_SCANCODE_RIGHT, "Right"},
            {SDL_SCANCODE_UP, "Up"}, {SDL_SCANCODE_DOWN, "Down"}};
        QStringList events;
        for (const auto& key : keys) {
            const int bits = (key.mod & KMOD_SHIFT ? 1 : 0) | (key.mod & KMOD_CTRL ? 2 : 0) |
                             (key.mod & KMOD_ALT ? 4 : 0) | (key.mod & KMOD_GUI ? 8 : 0);
            events += (key.pressed ? "+" : "-") + names.value(key.scancode, "?") + "/" + QString::number(bits);
        }
        return events.join(' ');
    }

    QString toHost(KeyMap& map, SDL_Scancode scancode, int mod, bool pressed = true, bool captured = true)
    {
        SDL_Keysym key = {};
        key.scancode = scancode;
        key.mod = (Uint16)mod;
        bool nonNormalized = false;
        QList<KeyMap::ModifierKey> events;
        if (map.translate(key, pressed, captured, nonNormalized, events)) {
            events.append({key.scancode, pressed, key.mod});
        }
        return described(events);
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

    void tabModifier_data()
    {
        QTest::addColumn<Os>("client");
        QTest::addColumn<Os>("host");
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("mod");
        QTest::addColumn<QString>("usual"); // name/bit
        QTest::addColumn<QString>("withTab");
        const int lgui = SDL_SCANCODE_LGUI, lalt = SDL_SCANCODE_LALT, lctrl = SDL_SCANCODE_LCTRL;
        QTest::newRow("Cmd, macos-windows") << Os::MacOS << Os::Windows << lgui << int(KMOD_LGUI) << "RCtrl/2" << "LAlt/4";
        QTest::newRow("Cmd, macos-linux") << Os::MacOS << Os::Linux << lgui << int(KMOD_LGUI) << "RCtrl/2" << "LAlt/4";
        QTest::newRow("Alt, windows-macos") << Os::Windows << Os::MacOS << lalt << int(KMOD_LALT) << "LAlt/4" << "LGui/8";
        QTest::newRow("Alt, linux-macos") << Os::Linux << Os::MacOS << lalt << int(KMOD_LALT) << "LAlt/4" << "LGui/8";
        QTest::newRow("Ctrl, windows-macos") << Os::Windows << Os::MacOS << lctrl << int(KMOD_LCTRL) << "LGui/8" << "LCtrl/2";
    }

    void tabModifier()
    {
        QFETCH(Os, client);
        QFETCH(Os, host);
        QFETCH(int, key);
        QFETCH(int, mod);
        QFETCH(QString, usual);
        QFETCH(QString, withTab);
        const auto modifier = (SDL_Scancode)key;
        const QString usualName = usual.section('/', 0, 0), usualBit = usual.section('/', 1);
        const QString tabName = withTab.section('/', 0, 0), tabBit = withTab.section('/', 1);
        const QString shifted = QString::number(tabBit.toInt() | 1);
        const QString swap = "-" + usualName + "/0 +" + withTab + " +Tab/" + tabBit;

        for (bool characters : {false, true}) {
            KeyMap map(client, host, true, characters);
            // Tab twice, then once with Shift: the modifier stays down
            QCOMPARE(toHost(map, modifier, mod), "+" + usual);
            QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod), swap);
            QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod, false), "-Tab/" + tabBit);
            QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod), "+Tab/" + tabBit);
            QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod, false), "-Tab/" + tabBit);
            QCOMPARE(toHost(map, SDL_SCANCODE_LSHIFT, mod | KMOD_LSHIFT), "+LShift/" + shifted);
            QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod | KMOD_LSHIFT), "+Tab/" + shifted);
            QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod | KMOD_LSHIFT, false), "-Tab/" + shifted);
            QCOMPARE(toHost(map, SDL_SCANCODE_LSHIFT, mod, false), "-LShift/" + tabBit);
            QCOMPARE(toHost(map, modifier, 0, false), "-" + tabName + "/0");
            // The next time starts anew
            QCOMPARE(toHost(map, modifier, mod), "+" + usual);
            QCOMPARE(toHost(map, modifier, 0, false), "-" + usualName + "/0");

            // Shift first
            toHost(map, SDL_SCANCODE_LSHIFT, KMOD_LSHIFT);
            toHost(map, modifier, mod | KMOD_LSHIFT);
            QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod | KMOD_LSHIFT),
                     key == SDL_SCANCODE_LGUI ? QString("+LAlt/7 -RCtrl/5 +Tab/5")
                                              : "-" + usualName + "/1 +" + tabName + "/" + shifted + " +Tab/" + shifted);
            toHost(map, SDL_SCANCODE_TAB, mod | KMOD_LSHIFT, false);
            toHost(map, SDL_SCANCODE_LSHIFT, mod, false);
            QCOMPARE(toHost(map, modifier, 0, false), "-" + tabName + "/0");
        }
    }

    void anotherKeySwapsTheTabModifierBack_data() { tabModifier_data(); }

    void anotherKeySwapsTheTabModifierBack()
    {
        QFETCH(Os, client);
        QFETCH(Os, host);
        QFETCH(int, key);
        QFETCH(int, mod);
        QFETCH(QString, usual);
        QFETCH(QString, withTab);
        const auto modifier = (SDL_Scancode)key;
        const QString usualName = usual.section('/', 0, 0), usualBit = usual.section('/', 1);
        KeyMap map(client, host, true, false);
        toHost(map, modifier, mod);
        toHost(map, SDL_SCANCODE_TAB, mod);
        QCOMPARE(toHost(map, SDL_SCANCODE_C, mod),
                 "-" + withTab.section('/', 0, 0) + "/0 +" + usual + " +C/" + usualBit);
        QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod, false), "-Tab/" + usualBit);
        QCOMPARE(toHost(map, SDL_SCANCODE_C, mod, false), "-C/" + usualBit);
        QCOMPARE(toHost(map, modifier, 0, false), "-" + usualName + "/0");
    }

    void noShiftWithOneModifierAloneOnTheWayBack()
    {
        KeyMap map(Os::MacOS, Os::Windows, true, false);
        toHost(map, SDL_SCANCODE_LGUI, KMOD_LGUI);
        toHost(map, SDL_SCANCODE_TAB, KMOD_LGUI);
        toHost(map, SDL_SCANCODE_LSHIFT, KMOD_LGUI | KMOD_LSHIFT);
        QCOMPARE(toHost(map, SDL_SCANCODE_C, KMOD_LGUI | KMOD_LSHIFT), QString("+RCtrl/7 -LAlt/3 +C/3"));
        QCOMPARE(toHost(map, SDL_SCANCODE_LGUI, KMOD_LSHIFT, false), QString("-RCtrl/1"));
    }

    void mouseButtonSwapsBackAfterABrowserTabOnly_data() { tabModifier_data(); }

    void mouseButtonSwapsBackAfterABrowserTabOnly()
    {
        QFETCH(Os, client);
        QFETCH(Os, host);
        QFETCH(int, key);
        QFETCH(int, mod);
        QFETCH(QString, usual);
        QFETCH(QString, withTab);
        const bool browser = key == SDL_SCANCODE_LCTRL;
        KeyMap map(client, host, true, false);
        QList<KeyMap::ModifierKey> before;
        toHost(map, (SDL_Scancode)key, mod);
        map.mousePressed((Uint16)mod, before);
        QCOMPARE(described(before), QString()); // no Tab yet

        toHost(map, SDL_SCANCODE_TAB, mod);
        map.mousePressed((Uint16)mod, before);
        QCOMPARE(described(before), browser ? QString("-LCtrl/0 +LGui/8") : QString());
        QCOMPARE(toHost(map, (SDL_Scancode)key, 0, false),
                 "-" + (browser ? usual : withTab).section('/', 0, 0) + "/0");
    }

    void escAndArrowsKeepTheModifierOfAWindowSwitch_data() { tabModifier_data(); }

    void escAndArrowsKeepTheModifierOfAWindowSwitch()
    {
        QFETCH(Os, client);
        QFETCH(Os, host);
        QFETCH(int, key);
        QFETCH(int, mod);
        QFETCH(QString, usual);
        QFETCH(QString, withTab);
        const bool windows = key != SDL_SCANCODE_LCTRL; // not browser tabs
        const QString tabName = withTab.section('/', 0, 0);
        const QHash<int, QString> keys = {{SDL_SCANCODE_ESCAPE, "Esc"}, {SDL_SCANCODE_LEFT, "Left"},
                                          {SDL_SCANCODE_RIGHT, "Right"}, {SDL_SCANCODE_UP, "Up"}, {SDL_SCANCODE_DOWN, "Down"}};
        for (auto it = keys.begin(); it != keys.end(); ++it) {
            for (int shift : {0, int(KMOD_LSHIFT)}) {
                const auto bits = [shift](const QString& name) {
                    return "/" + QString::number(name.section('/', 1).toInt() | (shift ? 1 : 0));
                };
                const QString up = shift ? "/1" : "/0";
                KeyMap map(client, host, true, false);
                toHost(map, (SDL_Scancode)key, mod);
                toHost(map, SDL_SCANCODE_TAB, mod);
                QCOMPARE(toHost(map, (SDL_Scancode)it.key(), mod | shift),
                         windows ? "+" + it.value() + bits(withTab)
                                 : "-" + tabName + up + " +" + usual.section('/', 0, 0) + bits(usual) +
                                   " +" + it.value() + bits(usual));
                toHost(map, (SDL_Scancode)it.key(), mod | shift, false);
                QCOMPARE(toHost(map, (SDL_Scancode)key, 0, false),
                         "-" + (windows ? withTab : usual).section('/', 0, 0) + "/0");
            }
        }
    }

    void missedReleaseOfTheTabModifierLeavesNothingDown()
    {
        for (SDL_Scancode next : {SDL_SCANCODE_C, SDL_SCANCODE_TAB, SDL_SCANCODE_LSHIFT}) {
            KeyMap map(Os::MacOS, Os::Windows, true, false);
            toHost(map, SDL_SCANCODE_LGUI, KMOD_LGUI);
            toHost(map, SDL_SCANCODE_TAB, KMOD_LGUI);
            QVERIFY(toHost(map, next, 0).startsWith("-LAlt/0 +"));
            QVERIFY(!toHost(map, next, 0).contains("Alt"));
        }
        KeyMap map(Os::MacOS, Os::Windows, true, false);
        toHost(map, SDL_SCANCODE_LGUI, KMOD_LGUI);
        toHost(map, SDL_SCANCODE_TAB, KMOD_LGUI);
        QCOMPARE(toHost(map, SDL_SCANCODE_LGUI, KMOD_LGUI), QString("-LAlt/0 +RCtrl/2"));
    }

    void tabModifierIsForgottenWhenAllKeysAreRaised()
    {
        KeyMap map(Os::MacOS, Os::Windows, true, false);
        toHost(map, SDL_SCANCODE_LGUI, KMOD_LGUI);
        toHost(map, SDL_SCANCODE_TAB, KMOD_LGUI);
        map.allKeysRaised();
        QCOMPARE(toHost(map, SDL_SCANCODE_C, KMOD_LGUI), QString("+C/2"));
        QCOMPARE(toHost(map, SDL_SCANCODE_LGUI, 0, false), QString("-RCtrl/0"));
    }

    void tabModifierIsReleasedAfterCaptureEnded()
    {
        KeyMap map(Os::MacOS, Os::Windows, true, false);
        toHost(map, SDL_SCANCODE_LGUI, KMOD_LGUI);
        toHost(map, SDL_SCANCODE_TAB, KMOD_LGUI);
        QCOMPARE(toHost(map, SDL_SCANCODE_LGUI, 0, false, false), QString("-LAlt/0"));
    }

    void otherTabsKeepTheirModifier_data()
    {
        QTest::addColumn<Os>("client");
        QTest::addColumn<Os>("host");
        QTest::addColumn<bool>("matchShortcuts");
        QTest::addColumn<bool>("captured");
        QTest::addColumn<int>("mod");
        QTest::addColumn<QString>("tab");
        QTest::newRow("Ctrl on a Mac") << Os::MacOS << Os::Windows << true << true << int(KMOD_LCTRL) << "+Tab/2";
        QTest::newRow("Option on a Mac") << Os::MacOS << Os::Windows << true << true << int(KMOD_LALT) << "+Tab/4";
        QTest::newRow("Cmd and Option") << Os::MacOS << Os::Windows << true << true << int(KMOD_LGUI | KMOD_LALT) << "+Tab/6";
        QTest::newRow("right Ctrl to a Mac") << Os::Windows << Os::MacOS << true << true << int(KMOD_RCTRL) << "+Tab/2";
        QTest::newRow("not captured, Cmd") << Os::MacOS << Os::Windows << true << false << int(KMOD_LGUI) << "+Tab/2";
        QTest::newRow("not captured, Alt") << Os::Windows << Os::MacOS << true << false << int(KMOD_LALT) << "+Tab/4";
        QTest::newRow("not captured, Ctrl to a Mac") << Os::Windows << Os::MacOS << true << false << int(KMOD_LCTRL) << "-LGui/0 +LCtrl/2 +Tab/2";
        QTest::newRow("setting off, Cmd") << Os::MacOS << Os::Windows << false << true << int(KMOD_LGUI) << "+Tab/8";
        QTest::newRow("setting off, Alt") << Os::Windows << Os::MacOS << false << true << int(KMOD_LALT) << "+Tab/4";
        QTest::newRow("macos-macos") << Os::MacOS << Os::MacOS << true << true << int(KMOD_LGUI) << "+Tab/8";
        QTest::newRow("windows-windows") << Os::Windows << Os::Windows << true << true << int(KMOD_LALT) << "+Tab/4";
        QTest::newRow("macos-stock") << Os::MacOS << Os::Unknown << true << true << int(KMOD_LGUI) << "+Tab/8";
    }

    void otherTabsKeepTheirModifier()
    {
        QFETCH(Os, client);
        QFETCH(Os, host);
        QFETCH(bool, matchShortcuts);
        QFETCH(bool, captured);
        QFETCH(int, mod);
        QFETCH(QString, tab);
        KeyMap map(client, host, matchShortcuts, false);
        QCOMPARE(toHost(map, SDL_SCANCODE_TAB, mod, true, captured), tab);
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
