#include "runner.h"

#include "remote_ultra/clipboardsdl3.h"

#include <QtGlobal>

#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)

#include "SDL_compat.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QProcess>

#include <memory>

// Exchanges content with another app, so it only runs on request: REMOTE_ULTRA_TEST_X11=1 inside xvfb-run.
class TestClipboardSdl3 : public QObject
{
    Q_OBJECT

    std::unique_ptr<QProcess> m_OtherApp;
    std::unique_ptr<Sdl3Clipboard> m_Clipboard;

    void copyInOtherApp(const QStringList& arguments)
    {
        m_OtherApp = std::make_unique<QProcess>();
        m_OtherApp->start(QCoreApplication::applicationFilePath(), arguments);
        QVERIFY(m_OtherApp->waitForStarted());
    }

    // Runs SDL's events, which also answer the other app, until the condition holds
    static bool pumpUntil(const std::function<bool()>& condition)
    {
        return QTest::qWaitFor([&condition]() {
            SDL_PumpEvents();
            return condition();
        }, 10000);
    }

    bool waitForChange()
    {
        const qint64 before = m_Clipboard->changeCount();
        return pumpUntil([this, before]() { return m_Clipboard->changeCount() != before; });
    }

    QByteArray pasteInOtherApp()
    {
        QProcess app;
        app.start(QCoreApplication::applicationFilePath(), { "--paste" });
        pumpUntil([&app]() { return app.state() == QProcess::NotRunning; });
        return app.readAllStandardOutput();
    }

private slots:
    void initTestCase()
    {
        if (!qEnvironmentVariableIsSet("REMOTE_ULTRA_TEST_X11")) {
            QSKIP("REMOTE_ULTRA_TEST_X11 is not set");
        }
        SDL_SetMainReady();
        qputenv("SDL_VIDEODRIVER", "x11");
        QCOMPARE(SDL_InitSubSystem(SDL_INIT_VIDEO), 0);
        QVERIFY(Sdl3Clipboard::isSupported());
    }

    void init()
    {
        m_Clipboard = std::make_unique<Sdl3Clipboard>([]() {});
    }

    void cleanup()
    {
        m_Clipboard.reset();
        if (m_OtherApp) {
            m_OtherApp->kill();
            m_OtherApp->waitForFinished();
            m_OtherApp.reset();
        }
    }

    void cleanupTestCase()
    {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }

    void textCopiedInAnotherAppIsTakenOnce()
    {
        copyInOtherApp({ "--copy", "h\u00e9llo" });
        QVERIFY(waitForChange());
        const auto item = m_Clipboard->takeItem();
        QVERIFY(item);
        QCOMPARE(item->text, QString("h\u00e9llo"));
        QVERIFY(!m_Clipboard->takeItem());
    }

    void imageCopiedInAnotherAppIsTakenAsPng()
    {
        copyInOtherApp({ "--copy-image", "3" });
        QVERIFY(waitForChange());
        const auto item = m_Clipboard->takeItem();
        QVERIFY(item);
        QCOMPARE(QImage::fromData(item->png, "PNG").width(), 3);
    }

    void passwordChangesTheClipboardButIsNotTaken()
    {
        copyInOtherApp({ "--copy-secret", "password" });
        QVERIFY(waitForChange());
        QVERIFY(!m_Clipboard->takeItem());
    }

    void identityFollowsTheContentInEveryWindow()
    {
        copyInOtherApp({ "--copy", "first" });
        QVERIFY(waitForChange());
        const QByteArray first = m_Clipboard->identity();
        Sdl3Clipboard otherWindow([]() {});
        otherWindow.changeCount();
        QVERIFY(!first.isEmpty());
        QCOMPARE(otherWindow.identity(), first);
        QVERIFY(first != QCryptographicHash::hash("first", QCryptographicHash::Sha256).toHex());

        copyInOtherApp({ "--copy", "second" });
        QVERIFY(waitForChange());
        QVERIFY(m_Clipboard->identity() != first);
    }

    void writtenTextIsPastedAndNotTakenBack()
    {
        m_Clipboard->write({ "from the host", QImage(), QByteArray() });
        m_Clipboard->changeCount();
        QVERIFY(!m_Clipboard->takeItem());
        QCOMPARE(pasteInOtherApp(), QByteArray("from the host"));
    }

    void writtenImageIsPasted()
    {
        QImage image(5, 1, QImage::Format_RGB32);
        image.fill(Qt::red);
        ClipboardItem item;
        QBuffer buffer(&item.png);
        QVERIFY(image.save(&buffer, "PNG"));
        m_Clipboard->write(item);
        QCOMPARE(pasteInOtherApp(), QByteArray("5 wide"));
    }

    void itemOverTheLimitIsTakenSoThatItsRefusalShows()
    {
        copyInOtherApp({ "--copy-large", QString::number(ClipboardData::MAX_BODY_BYTES + 100) });
        QVERIFY(waitForChange());
        const auto item = m_Clipboard->takeItem();
        QVERIFY(item);
        QVERIFY(!ClipboardData::encode(*item));
    }

    void largestItemDoesNotEndTheProcess()
    {
        QVERIFY(!m_Clipboard->write({ QString(int(ClipboardData::MAX_BODY_BYTES), 'a'), QImage(), QByteArray() }));
        QVERIFY(m_Clipboard->write({ QString(int(ClipboardData::MAX_BODY_BYTES) - 1024, 'b'), QImage(), QByteArray() }));
        QCOMPARE(pasteInOtherApp().size(), ClipboardData::MAX_BODY_BYTES - 1024);
    }
};

REGISTER_TEST(TestClipboardSdl3)
#include "tst_clipboardsdl3.moc"

#endif
