#include "runner.h"
#include "fakehost.h"

#include "remote_ultra/clipboardworker.h"
#include "remote_ultra/ctrlaltdel.h"

#include <QThreadPool>

#include <atomic>

class TestCtrlAltDel : public QObject
{
    Q_OBJECT

private slots:
    void isOfferedOnlyWithSupportAndFullAccess_data()
    {
        QTest::addColumn<bool>("supported");
        QTest::addColumn<QString>("access");
        QTest::addColumn<bool>("offered");
        QTest::newRow("full access") << true << QString() << true;
        QTest::newRow("view only") << true << "view" << false;
        QTest::newRow("controllers only") << true << "gamepad" << false;
        QTest::newRow("stock host, or option off") << false << QString() << false;
    }

    void isOfferedOnlyWithSupportAndFullAccess()
    {
        QFETCH(bool, supported);
        QFETCH(QString, access);
        QTEST(CtrlAltDel::isOffered(supported, access), "offered");
    }

    void asksTheHostOnce_data()
    {
        QTest::addColumn<QByteArray>("status");
        QTest::addColumn<bool>("failure");
        QTest::newRow("pressed") << QByteArray("204 No Content") << false;
        QTest::newRow("refused") << QByteArray("403 Forbidden") << true;
        QTest::newRow("not possible") << QByteArray("501 Not Implemented") << true;
    }

    void asksTheHostOnce()
    {
        QFETCH(QByteArray, status);
        const QByteArray rikey(16, 1);
        FakeHost host;
        host.onRequest = [&status](const FakeHost::Request&) { return FakeHost::answer(status, {}); };
        std::atomic_bool failed { false };

        CtrlAltDel::send(host.url(), QSslConfiguration(), QSslCertificate(), rikey, [&failed]() { failed = true; });
        const bool ended = QTest::qWaitFor([]() { return QThreadPool::globalInstance()->activeThreadCount() == 0; }, 20000);
        QThreadPool::globalInstance()->waitForDone(); // it uses what is on this stack

        QVERIFY(ended);
        QCOMPARE(host.requests.size(), 1);
        QCOMPARE(host.requests[0].line, QByteArray("POST /remote-ultra/ctrl-alt-del"));
        QVERIFY(host.requests[0].head.toLower().contains("x-remote-ultra-session: " + ClipboardData::sessionToken(rikey)));
        QTEST(failed.load(), "failure");
    }
};

REGISTER_TEST(TestCtrlAltDel)
#include "tst_ctrlaltdel.moc"
