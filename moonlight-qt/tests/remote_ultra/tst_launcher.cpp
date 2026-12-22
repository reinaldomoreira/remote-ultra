#include "runner.h"

#include "cli/commandlineparser.h"
#include "remote_ultra/launcher.h"

#include <QTemporaryDir>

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
        QCOMPARE(Launcher::arguments("uuid", "42", false),
                 QStringList({ "stream", "--absolute-mouse", "--", "uuid", "42" }));
    }

    void exclusiveFullscreenBecomesBorderless()
    {
        QCOMPARE(Launcher::arguments("uuid", "42", true),
                 QStringList({ "stream", "--absolute-mouse", "--display-mode", "borderless", "--", "uuid", "42" }));
    }

    void streamCommandAcceptsTheArguments()
    {
        StreamingPreferences* preferences = StreamingPreferences::get();
        preferences->windowMode = StreamingPreferences::WM_FULLSCREEN;
        preferences->absoluteMouseMode = false;
        const QStringList arguments = QStringList("moonlight")
                + Launcher::arguments("uuid", "42", true);

        QCOMPARE(GlobalCommandLineParser().parse(arguments), GlobalCommandLineParser::StreamRequested);
        StreamCommandLineParser parser;
        parser.parse(arguments, preferences);

        QCOMPARE(parser.getHost(), QString("uuid"));
        QCOMPARE(parser.getAppName(), QString("42"));
        QCOMPARE(preferences->windowMode, StreamingPreferences::WM_FULLSCREEN_DESKTOP);
        QVERIFY(preferences->absoluteMouseMode);
    }

    void appImageIsUsedOnlyFromInsideItsMount()
    {
        const QByteArray appDir = qgetenv("APPDIR"), appImage = qgetenv("APPIMAGE");
        qputenv("APPIMAGE", "/images/some.AppImage");

        qputenv("APPDIR", QFile::encodeName(QCoreApplication::applicationDirPath()));
        const QString inside = Launcher::program();
        QTemporaryDir other;
        qputenv("APPDIR", QFile::encodeName(other.path()));
        const QString outside = Launcher::program();
        qunsetenv("APPDIR");
        const QString withoutMount = Launcher::program();

        appDir.isNull() ? qunsetenv("APPDIR") : qputenv("APPDIR", appDir);
        appImage.isNull() ? qunsetenv("APPIMAGE") : qputenv("APPIMAGE", appImage);
        QCOMPARE(inside, QString("/images/some.AppImage"));
        QCOMPARE(outside, QCoreApplication::applicationFilePath());
        QCOMPARE(withoutMount, QCoreApplication::applicationFilePath());
    }
};

REGISTER_TEST(TestLauncher)
#include "tst_launcher.moc"
