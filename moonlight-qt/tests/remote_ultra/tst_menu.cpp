#include "runner.h"

#include "cli/commandlineparser.h"
#include "remote_ultra/menu.h"

using Action = StreamMenu::Action;

namespace
{
    SDL_Event key(SDL_Keycode sym, int mod = KMOD_NONE, bool repeat = false)
    {
        SDL_Event event = {};
        event.type = SDL_KEYDOWN;
        event.key.state = SDL_PRESSED;
        event.key.repeat = repeat;
        event.key.keysym.sym = sym;
        event.key.keysym.mod = (Uint16)mod;
        return event;
    }

    SDL_Event combo(bool repeat = false)
    {
        return key(SDLK_o, KMOD_LCTRL | KMOD_LALT | KMOD_LSHIFT, repeat);
    }

    // Presses the keys in order and returns what the last one did
    StreamMenu::Result press(StreamMenu& menu, const QList<SDL_Keycode>& keys)
    {
        StreamMenu::Result result;
        for (SDL_Keycode sym : keys) {
            result = menu.handleEvent(key(sym));
        }
        return result;
    }

    const QStringList MONITORS { "Monitor 1", "Monitor 2", "Monitor 3" };
}

class TestMenu : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        StreamingPreferences::get()->reload();
    }

    void longLinesBreakBetweenWords_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("shown");
        QTest::newRow("fits") << "exactly 20 letters!!" << "exactly 20 letters!!";
        QTest::newRow("one break") << "choose the microphone now" << "choose the\n  microphone now";
        QTest::newRow("space at the limit") << "exactly 20 letters!! and" << "exactly 20 letters!!\n  and";
        QTest::newRow("several breaks") << "> one two three four five six seven eight nine"
                                        << "> one two three four\n  five six seven\n  eight nine";
        QTest::newRow("only the long line") << "short\nchoose the microphone now\nshort"
                                            << "short\nchoose the\n  microphone now\nshort";
        QTest::newRow("no space") << "  averyveryverylongdevicename" << "  averyveryverylongd\n  evicename";
    }

    void longLinesBreakBetweenWords()
    {
        QFETCH(QString, text);
        QTEST(StreamMenu::wrapped(text, 20), "shown");
    }

    void closedMenuLeavesInputAlone()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);

        QVERIFY(!menu.handleEvent(key(SDLK_o)).consumed);
        QVERIFY(!menu.handleEvent(key(SDLK_RETURN)).consumed);
        QVERIFY(!menu.isOpen());
        QCOMPARE(menu.text(), QString());
    }

    void comboTogglesTheMenu()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);

        QVERIFY(menu.handleEvent(combo()).consumed);
        QVERIFY(menu.isOpen());
        QVERIFY(menu.handleEvent(combo(true)).consumed);
        QVERIFY(menu.isOpen());
        QVERIFY(menu.handleEvent(combo()).consumed);
        QVERIFY(!menu.isOpen());
    }

    void comboWorksByPositionOnANonLatinLayout()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);
        SDL_Event event = combo();
        event.key.keysym.sym = 0x449;
        event.key.keysym.scancode = SDL_SCANCODE_O;

        menu.handleEvent(event);

        QVERIFY(menu.isOpen());
    }

    void openMenuSwallows_data()
    {
        QTest::addColumn<int>("type");
        QTest::addColumn<bool>("swallowed");
        QTest::newRow("key press") << (int)SDL_KEYDOWN << true;
        QTest::newRow("key release") << (int)SDL_KEYUP << true;
        QTest::newRow("mouse motion") << (int)SDL_MOUSEMOTION << true;
        QTest::newRow("mouse press") << (int)SDL_MOUSEBUTTONDOWN << true;
        QTest::newRow("mouse release") << (int)SDL_MOUSEBUTTONUP << false;
        QTest::newRow("wheel") << (int)SDL_MOUSEWHEEL << true;
        QTest::newRow("gamepad press") << (int)SDL_CONTROLLERBUTTONDOWN << true;
        QTest::newRow("gamepad release") << (int)SDL_CONTROLLERBUTTONUP << false;
        QTest::newRow("gamepad stick") << (int)SDL_CONTROLLERAXISMOTION << false;
        QTest::newRow("touch press") << (int)SDL_FINGERDOWN << true;
        QTest::newRow("touch release") << (int)SDL_FINGERUP << false;
        QTest::newRow("window event") << (int)SDL_WINDOWEVENT << false;
        QTest::newRow("quit") << (int)SDL_QUIT << false;
    }

    void openMenuSwallows()
    {
        QFETCH(int, type);
        QFETCH(bool, swallowed);
        StreamMenu menu(MONITORS, "Monitor 1", 30000);
        menu.handleEvent(combo());
        SDL_Event event = {};
        event.type = (Uint32)type;

        QCOMPARE(menu.handleEvent(event).consumed, swallowed);
        QVERIFY(menu.isOpen());
    }

    void swallowedGamepadPressIsNeverReleased()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);
        SDL_Event press = {}, release = {}, otherGamepad = {};
        press.type = SDL_CONTROLLERBUTTONDOWN;
        press.cbutton.button = SDL_CONTROLLER_BUTTON_START;
        release = press;
        release.type = SDL_CONTROLLERBUTTONUP;
        otherGamepad = release;
        otherGamepad.cbutton.which = 1;
        menu.handleEvent(combo());

        QVERIFY(menu.handleEvent(press).consumed);
        QVERIFY(!menu.handleEvent(otherGamepad).consumed);
        menu.handleEvent(combo()); // closes it
        QVERIFY(menu.handleEvent(release).consumed);

        QVERIFY(!menu.handleEvent(press).consumed);
        QVERIFY(!menu.handleEvent(release).consumed);
    }

    void arrowsWrapAround()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Monitor\n  Quality\n  Quit"));

        press(menu, { SDLK_UP });
        QCOMPARE(menu.text(), QString("  Monitor\n  Quality\n> Quit"));

        press(menu, { SDLK_DOWN });
        QCOMPARE(menu.text(), QString("> Monitor\n  Quality\n  Quit"));
    }

    void microphoneIsOfferedOnceItHasAState()
    {
        StreamMenu menu({}, QString(), 30000);
        menu.setMicrophone(MicrophoneData::State::Off);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Quality\n  Turn microphone on\n  Quit"));

        const StreamMenu::Result result = press(menu, { SDLK_DOWN, SDLK_RETURN });
        QCOMPARE(result.action, Action::SetMicrophone);
        QVERIFY(result.microphoneOn);
        QVERIFY(!menu.isOpen());
    }

    void microphoneComesBeforeTheFiles()
    {
        StreamMenu menu({}, QString(), 30000);
        menu.setMicrophone(MicrophoneData::State::Off);
        menu.setFiles(true, false);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Quality\n  Turn microphone on\n  Send copied files\n  Save copied files\n  Quit"));
        QCOMPARE(press(menu, { SDLK_DOWN, SDLK_DOWN, SDLK_RETURN }).action, Action::SendFiles);
    }

    void microphoneThatIsOnCanBeTurnedOff()
    {
        StreamMenu menu({}, QString(), 30000, false);
        menu.setMicrophone(MicrophoneData::State::On);
        menu.handleEvent(combo());

        QCOMPARE(menu.text(), QString("> Turn microphone off\n  Quit"));
        const StreamMenu::Result result = press(menu, { SDLK_RETURN });
        QCOMPARE(result.action, Action::SetMicrophone);
        QVERIFY(!result.microphoneOn);
    }

    void escapeGoesBackThenCloses()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);
        menu.handleEvent(combo());

        press(menu, { SDLK_RETURN, SDLK_ESCAPE });
        QCOMPARE(menu.text(), QString("> Monitor\n  Quality\n  Quit"));

        const auto result = press(menu, { SDLK_ESCAPE });
        QVERIFY(result.consumed);
        QCOMPARE(result.action, Action::None);
        QVERIFY(!menu.isOpen());
    }

    void heldEnterChoosesOnlyOnce()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);
        menu.handleEvent(combo());
        press(menu, { SDLK_RETURN, SDLK_DOWN });

        QCOMPARE(menu.handleEvent(key(SDLK_RETURN, KMOD_NONE, true)).action, Action::None);
        QVERIFY(menu.isOpen());
    }

    void monitorPageStartsAtTheCurrentOneAndSwitches()
    {
        StreamMenu menu(MONITORS, "Monitor 2", 30000);
        menu.handleEvent(combo());
        press(menu, { SDLK_RETURN });
        QCOMPARE(menu.text(), QString("  Monitor 1\n> Monitor 2 *\n  Monitor 3"));

        const auto result = press(menu, { SDLK_DOWN, SDLK_RETURN });

        QVERIFY(result.consumed);
        QCOMPARE(result.action, Action::SwitchMonitor);
        QCOMPARE(result.monitor, QString("Monitor 3"));
        QVERIFY(!menu.isOpen());
    }

    void choosingTheCurrentMonitorOnlyCloses()
    {
        StreamMenu menu(MONITORS, "Monitor 2", 30000);
        menu.handleEvent(combo());

        const auto result = press(menu, { SDLK_RETURN, SDLK_RETURN });

        QCOMPARE(result.action, Action::None);
        QVERIFY(!menu.isOpen());
    }

    void qualityPageSetsTheBitrate()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000);
        menu.handleEvent(combo());
        press(menu, { SDLK_DOWN, SDLK_RETURN });
        QCOMPARE(menu.text(), QString("  Low (10 Mbps)\n> Medium (30 Mbps) *\n  High (80 Mbps)"));

        const auto result = press(menu, { SDLK_DOWN, SDLK_KP_ENTER });

        QCOMPARE(result.action, Action::SetBitrate);
        QCOMPARE(result.bitrateKbps, 80000);
    }

    void stockHostHasNoMonitorItem()
    {
        StreamMenu menu({}, QString(), 20000);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Quality\n  Quit"));

        const auto result = press(menu, { SDLK_DOWN, SDLK_RETURN });

        QCOMPARE(result.action, Action::Quit);
        QVERIFY(!menu.isOpen());
    }

    void onlyQuitIsLeftWhenTheStreamCannotReopen()
    {
        StreamMenu menu(MONITORS, "Monitor 1", 30000, false);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Quit"));

        const auto result = press(menu, { SDLK_RETURN });

        QCOMPARE(result.action, Action::Quit);
        QVERIFY(!menu.isOpen());
    }

    void fileChoicesCloseTheMenu_data()
    {
        QTest::addColumn<int>("steps");
        QTest::addColumn<int>("action");
        QTest::newRow("send") << 1 << (int)Action::SendFiles;
        QTest::newRow("save") << 2 << (int)Action::SaveFiles;
        QTest::newRow("cancel") << 3 << (int)Action::CancelFiles;
        QTest::newRow("quit") << 4 << (int)Action::Quit;
    }

    void fileChoicesCloseTheMenu()
    {
        QFETCH(int, steps);
        QFETCH(int, action);
        StreamMenu menu({}, QString(), 20000);
        menu.setFiles(true, true);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Quality\n  Send copied files\n  Save copied files\n  Cancel file transfer\n  Quit"));

        for (int i = 0; i < steps; i++) {
            press(menu, { SDLK_DOWN });
        }

        QCOMPARE((int)press(menu, { SDLK_RETURN }).action, action);
        QVERIFY(!menu.isOpen());
    }

    void ctrlAltDelComesBeforeQuitWhenTheHostOffersIt()
    {
        StreamMenu menu({}, QString(), 20000);
        menu.setFiles(true, false);
        menu.setCtrlAltDel(true);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Quality\n  Send copied files\n  Save copied files\n  Send Ctrl+Alt+Del\n  Quit"));

        QCOMPARE(press(menu, { SDLK_UP, SDLK_UP, SDLK_RETURN }).action, Action::CtrlAltDel);
        QVERIFY(!menu.isOpen());
    }

    void nothingToCancelWithoutATransfer()
    {
        StreamMenu menu({}, QString(), 20000);
        menu.setFiles(true, false);
        menu.handleEvent(combo());
        QCOMPARE(menu.text(), QString("> Quality\n  Send copied files\n  Save copied files\n  Quit"));
    }

    void transferThatEndsKeepsAnOpenMenu()
    {
        StreamMenu menu({}, QString(), 20000);
        menu.setFiles(true, true);
        menu.handleEvent(combo());
        const QString text = menu.text();

        menu.setFiles(true, false);

        QCOMPARE(menu.text(), text);
    }

    void relaunch_data()
    {
        QTest::addColumn<QStringList>("current");
        QTest::addColumn<int>("bitrate");
        QTest::addColumn<QStringList>("expected");
        QTest::newRow("started from the GUI")
            << QStringList() << 0 << QStringList({ "stream", "--", "uuid", "New" });
        QTest::newRow("started from the GUI, new bitrate")
            << QStringList() << 10000 << QStringList({ "stream", "--bitrate", "10000", "--", "uuid", "New" });
        QTest::newRow("options survive a monitor switch")
            << QStringList({ "stream", "host", "Old", "--absolute-mouse", "--display-mode", "borderless" }) << 0
            << QStringList({ "stream", "--absolute-mouse", "--display-mode", "borderless", "--", "uuid", "New" });
        QTest::newRow("options before and between the names")
            << QStringList({ "--fps", "60", "stream", "-resolution", "800x600", "host", "--fps=30", "Old" }) << 0
            << QStringList({ "stream", "--fps", "60", "-resolution", "800x600", "--fps=30", "--", "uuid", "New" });
        QTest::newRow("names after a double dash")
            << QStringList({ "stream", "--hdr", "--", "host", "-Old" }) << 0
            << QStringList({ "stream", "--hdr", "--", "uuid", "New" });
        QTest::newRow("bitrate goes last")
            << QStringList({ "stream", "host", "Old", "--bitrate", "5000", "--hdr" }) << 80000
            << QStringList({ "stream", "--bitrate", "5000", "--hdr", "--bitrate", "80000", "--", "uuid", "New" });
    }

    void relaunch()
    {
        QFETCH(QStringList, current);
        QFETCH(int, bitrate);
        QFETCH(QStringList, expected);

        QCOMPARE(StreamMenu::relaunchArguments(current, "uuid", "New", bitrate), expected);
    }

    void switchToAMonitorKeepsTheUsersOptions()
    {
        QCOMPARE(StreamMenu::relaunchArguments({ "stream", "host", "Desktop", "--fps", "120" }, "uuid", "42", 30000,
                                               { "--absolute-mouse" }),
                 QStringList({ "stream", "--fps", "120", "--absolute-mouse", "--bitrate", "30000", "--", "uuid", "42" }));
    }

    void realParserAcceptsAnAppNamedLikeAnOption()
    {
        const QStringList arguments = QStringList("moonlight")
                + StreamMenu::relaunchArguments({ "--fps", "60", "stream", "host", "Old" }, "uuid", "--Game", 10000);

        QCOMPARE(GlobalCommandLineParser().parse(arguments), GlobalCommandLineParser::StreamRequested);
        StreamCommandLineParser parser;
        parser.parse(arguments, StreamingPreferences::get());

        QCOMPARE(parser.getHost(), QString("uuid"));
        QCOMPARE(parser.getAppName(), QString("--Game"));
        QCOMPARE(StreamingPreferences::get()->fps, 60);
    }

    void appendedBitrateWinsInTheRealParser_data()
    {
        QTest::addColumn<QStringList>("options");
        QTest::newRow("alone") << QStringList();
        QTest::newRow("over an earlier one") << QStringList({ "--bitrate", "5000" });
        QTest::newRow("over an earlier one with =") << QStringList({ "--bitrate=5000" });
        QTest::newRow("over the default of a resolution") << QStringList({ "--4K", "--fps", "120" });
    }

    void appendedBitrateWinsInTheRealParser()
    {
        QFETCH(QStringList, options);
        StreamingPreferences* preferences = StreamingPreferences::get();
        const QStringList current = QStringList({ "stream", "host", "Old" }) + options;

        StreamCommandLineParser parser;
        parser.parse(QStringList("moonlight") + StreamMenu::relaunchArguments(current, "uuid", "New", 80000),
                     preferences);

        QCOMPARE(preferences->bitrateKbps, 80000);
        QCOMPARE(parser.getHost(), QString("uuid"));
        QCOMPARE(parser.getAppName(), QString("New"));
    }
};

REGISTER_TEST(TestMenu)
#include "tst_menu.moc"
