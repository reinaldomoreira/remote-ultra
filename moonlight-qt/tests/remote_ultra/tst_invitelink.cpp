#include "runner.h"
#include "remote_ultra/invitelink.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileOpenEvent>
#include <QLocalSocket>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>

#define PAGE "https://example.org/app/invite/"

static const QString CODE = "-_" + QString(42, 'a');
static const QString OTHER = QString(44, 'B');

class TestInviteLink : public QObject
{
    Q_OBJECT

private:
    static QString settingsId()
    {
        return QCryptographicHash::hash(QSettings().fileName().toUtf8(), QCryptographicHash::Sha256).toHex();
    }

    static QString address()
    {
        QFile file(hostFilePath(settingsId(), "invitations"));
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void onlyAWholeLinkHasACode_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("code");

        QTest::newRow("code") << CODE << CODE;
        QTest::newRow("scheme") << "remote-ultra:invite/" + CODE << CODE;
        QTest::newRow("page") << PAGE "#" + CODE << CODE;
        QTest::newRow("empty") << "" << "";
        QTest::newRow("scheme without the path") << "remote-ultra:" + CODE << "";
        QTest::newRow("scheme with slashes") << "remote-ultra://invite/" + CODE << "";
        QTest::newRow("other scheme") << "remote:invite/" + CODE << "";
        QTest::newRow("space around") << " \t" + CODE + "\r\n" << CODE;
        QTest::newRow("space in the address") << "https://example.org/a b/invite/#" + CODE << "";
        QTest::newRow("other path") << "https://example.org/other/#" + CODE << "";
        QTest::newRow("not encrypted") << "http://example.org/app/invite/#" + CODE << "";
        QTest::newRow("query") << PAGE "?" + CODE << "";
        QTest::newRow("short") << CODE.chopped(1) << "";
        QTest::newRow("long") << CODE + 'a' << "";
        QTest::newRow("two lines") << CODE + '\n' + CODE << "";
        QTest::newRow("quote") << "remote-ultra:invite/\"" + CODE.chopped(1) << "";
        QTest::newRow("escaped") << "remote-ultra:invite/%61" + CODE.chopped(1) << "";
        QTest::newRow("other alphabet") << QString(44, QChar(0x0660)) << "";
    }

    void onlyAWholeLinkHasACode()
    {
        QFETCH(QString, text);
        QFETCH(QString, code);
        QCOMPARE(InviteOpener::parse(text), code);
    }

    void withoutAPageNothingIsAccepted()
    {
        char program[] = "app", action[] = "invite";
        QByteArray argument = CODE.toLatin1();
        char* argv[] { program, action, argument.data(), nullptr };
        int argc = 3;
        QString code;
        QVERIFY(!InviteOpener::takeArguments(argc, argv, QString(), code));
        QCOMPARE(argc, 1);

        InviteOpener opener { QString() };
        QVERIFY(!opener.available());
        QVERIFY(opener.start(true));
        QVERIFY(HostLock(settingsId(), HostLock::Purpose::Invitations).tryLock());
    }

    void pageIsOursOrALocalTest()
    {
        QCOMPARE(InviteOpener::page(PAGE, QString()), PAGE);
        QCOMPARE(InviteOpener::page(PAGE, "http://127.0.0.1:8080/invite/"), "http://127.0.0.1:8080/invite/");
        QCOMPARE(InviteOpener::page(PAGE, "http://example.com/invite/"), PAGE);
        QCOMPARE(InviteOpener::page("https://example.org/invite", QString()), QString());
        QCOMPARE(InviteOpener::page(QString(), QString()), QString());
    }

    void argumentsOfAnInvitationNeverReachQt_data()
    {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<bool>("accepted");
        QTest::addColumn<QString>("code");
        QTest::addColumn<int>("left");

        const QString link = "remote-ultra:invite/" + CODE;
        QTest::newRow("link") << QStringList { "invite", link } << true << CODE << 1;
        QTest::newRow("code") << QStringList { "invite", CODE } << true << CODE << 1;
        QTest::newRow("nothing") << QStringList { "invite" } << false << QString() << 1;
        QTest::newRow("option") << QStringList { "invite", "--version" } << false << QString() << 1;
        QTest::newRow("option after") << QStringList { "invite", link, "-platform" } << false << QString() << 1;
        QTest::newRow("option before") << QStringList { "invite", "-platform", link } << false << QString() << 1;
        QTest::newRow("no arguments") << QStringList {} << true << QString() << 1;
        QTest::newRow("another action") << QStringList { "stream", "invite", CODE } << true << QString() << 4;
    }

    void argumentsOfAnInvitationNeverReachQt()
    {
        QFETCH(QStringList, arguments);
        QList<QByteArray> texts { "app" };
        for (const QString& argument : arguments) {
            texts << argument.toLatin1();
        }
        QList<char*> argv;
        for (QByteArray& text : texts) {
            argv << text.data();
        }
        argv << nullptr;
        int argc = int(texts.size());
        const QString folder = QDir::currentPath();

        QString code;
        const bool accepted = InviteOpener::takeArguments(argc, argv.data(), PAGE, code);
        QDir::setCurrent(folder);

        QTEST(accepted, "accepted");
        QTEST(code, "code");
        QTEST(argc, "left");
        QVERIFY(!argv.at(argc));
    }

    void runningWindowGetsTheCode()
    {
        InviteOpener running(PAGE);
        QVERIFY(running.start(true));
        QSignalSpy changed(&running, &InviteOpener::codeChanged);

        QVERIFY(!InviteOpener(PAGE, CODE).start(true));
        QTRY_COMPARE(changed.count(), 1);
        QCOMPARE(running.code(), CODE);

        QVERIFY(!InviteOpener(PAGE, OTHER).start(true));
        QTRY_COMPARE(running.code(), OTHER);

        running.clear();
        QCOMPARE(running.code(), QString());
    }

    void withoutARunningWindowTheCodeStays()
    {
        InviteOpener stream(PAGE);
        QVERIFY(stream.start(false));

        InviteOpener opener(PAGE, CODE);
        QVERIFY(opener.start(true));
        QCOMPARE(opener.code(), CODE);
        QCOMPARE(stream.code(), QString());
    }

    void secondWindowOpensAsBefore()
    {
        InviteOpener first(PAGE);
        QVERIFY(first.start(true));
        InviteOpener second(PAGE);
        QVERIFY(second.start(true));
    }

    void windowThatDoesNotAnswerIsNotDoubled()
    {
        HostLock busy(settingsId(), HostLock::Purpose::Invitations);
        QVERIFY(busy.tryLock());
        QTest::ignoreMessage(QtCriticalMsg, "The app is already open, but did not take the invitation");
        QVERIFY(!InviteOpener(PAGE, CODE).start(true, 0));
    }

    void otherMessagesAreRefused_data()
    {
        QTest::addColumn<QByteArray>("message");

        QTest::newRow("link") << "remote-ultra:invite/" + CODE.toLatin1() + '\n';
        QTest::newRow("wrong letter") << QByteArray(43, 'a') + "!\n";
        QTest::newRow("no end") << QByteArray(45, 'a');
        QTest::newRow("large") << QByteArray(1 << 20, 'a');
        QTest::newRow("unfinished, until the time is over") << QByteArray(10, 'a');
    }

    void otherMessagesAreRefused()
    {
        QFETCH(QByteArray, message);
        InviteOpener running(PAGE);
        QVERIFY(running.start(true));

        QLocalSocket socket;
        socket.connectToServer(address());
        QVERIFY(socket.waitForConnected());
        socket.write(message);
        QTRY_COMPARE_WITH_TIMEOUT(socket.state(), QLocalSocket::UnconnectedState, 20000);
        QCOMPARE(socket.readAll(), QByteArray());
        QCOMPARE(running.code(), QString());
    }

    void linkFromTheSystemIsTaken()
    {
        InviteOpener running(PAGE);
        QVERIFY(running.start(true));

        QFileOpenEvent bad(QUrl("remote-ultra:invite/" + CODE + "?x"));
        QTest::ignoreMessage(QtWarningMsg, "Refused an invitation link that is not valid");
        QCoreApplication::sendEvent(qApp, &bad);
        QCOMPARE(running.code(), QString());

        QFileOpenEvent good(QUrl("remote-ultra:invite/" + CODE));
        QCoreApplication::sendEvent(qApp, &good);
        QCOMPARE(running.code(), CODE);
    }
};

REGISTER_TEST(TestInviteLink)
#include "tst_invitelink.moc"
