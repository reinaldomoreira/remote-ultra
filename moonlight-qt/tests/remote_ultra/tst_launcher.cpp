#include "runner.h"

#include "cli/commandlineparser.h"
#include "remote_ultra/launcher.h"
#include "remote_ultra/menu.h"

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
        QCOMPARE(Launcher::monitorOptions(false), QStringList({ "--absolute-mouse" }));
    }

    void exclusiveFullscreenBecomesBorderless()
    {
        QCOMPARE(Launcher::monitorOptions(true), QStringList({ "--absolute-mouse", "--display-mode", "borderless" }));
    }

    void streamCommandAcceptsTheArguments()
    {
        StreamingPreferences* preferences = StreamingPreferences::get();
        preferences->windowMode = StreamingPreferences::WM_FULLSCREEN;
        preferences->absoluteMouseMode = false;
        const QStringList arguments = QStringList("moonlight")
                + StreamMenu::relaunchArguments({}, "uuid", "42", 0, Launcher::monitorOptions(true));

        QCOMPARE(GlobalCommandLineParser().parse(arguments), GlobalCommandLineParser::StreamRequested);
        StreamCommandLineParser parser;
        parser.parse(arguments, preferences);

        QCOMPARE(parser.getHost(), QString("uuid"));
        QCOMPARE(parser.getAppName(), QString("42"));
        QCOMPARE(preferences->windowMode, StreamingPreferences::WM_FULLSCREEN_DESKTOP);
        QVERIFY(preferences->absoluteMouseMode);
    }

    void processKnowsWhetherItContinuesAStream_data()
    {
        QTest::addColumn<bool>("continues");
        QTest::addColumn<QByteArray>("expected");
        QTest::newRow("opened by the user") << false << QByteArray("launched");
        QTest::newRow("relaunched") << true << QByteArray("continued");
    }

    void processKnowsWhetherItContinuesAStream()
    {
        QFETCH(bool, continues);
        QFETCH(QByteArray, expected);
        QTemporaryDir directory;
        QFile file(directory.filePath("launch")); // written by the new process, see main.cpp

        QVERIFY(Launcher::start({ "--print-launch", file.fileName() }, QString(), continues));
        QTRY_VERIFY_WITH_TIMEOUT(file.exists(), 30000);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), expected);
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
