#include "runner.h"

#include "cli/commandlineparser.h"
#include "remote_ultra/launcher.h"

class TestLauncher : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        StreamingPreferences::get()->reload();
    }

    void monitorOpensWithAbsoluteMouse()
    {
        QCOMPARE(Launcher::arguments("uuid", "Monitor 1", false),
                 QStringList({ "stream", "uuid", "Monitor 1", "--absolute-mouse" }));
    }

    void exclusiveFullscreenBecomesBorderless()
    {
        QCOMPARE(Launcher::arguments("uuid", "Monitor 1", true),
                 QStringList({ "stream", "uuid", "Monitor 1", "--absolute-mouse", "--display-mode", "borderless" }));
    }

    void streamCommandAcceptsTheArguments()
    {
        StreamingPreferences* preferences = StreamingPreferences::get();
        preferences->windowMode = StreamingPreferences::WM_FULLSCREEN;
        preferences->absoluteMouseMode = false;
        const QStringList arguments = QStringList("moonlight")
                + Launcher::arguments("uuid", "Monitor 1: DELL (primary, 2560x1440)", true);

        QCOMPARE(GlobalCommandLineParser().parse(arguments), GlobalCommandLineParser::StreamRequested);
        StreamCommandLineParser parser;
        parser.parse(arguments, preferences);

        QCOMPARE(parser.getHost(), QString("uuid"));
        QCOMPARE(parser.getAppName(), QString("Monitor 1: DELL (primary, 2560x1440)"));
        QCOMPARE(preferences->windowMode, StreamingPreferences::WM_FULLSCREEN_DESKTOP);
        QVERIFY(preferences->absoluteMouseMode);
    }
};

REGISTER_TEST(TestLauncher)
#include "tst_launcher.moc"
