#include "runner.h"

#include "remote_ultra/microphone.h"

#include <QNetworkDatagram>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtEndian>

#include <memory>

using State = MicrophoneData::State;

namespace
{
    const QByteArray RIKEY = QByteArray::fromHex("000102030405060708090a0b0c0d0e0f");
    const QByteArray PACKET_SOUND(960 * 2, 0);

    // The host's HTTPS server and audio port. Holds a request that it has no answer for.
    struct FakeHost : QTcpServer
    {
        QByteArrayList requests; // verb and path
        QByteArrayList answers;  // to the next POSTs; a DELETE gets 204
        QTcpSocket* held = nullptr;
        QUdpSocket audio;

        FakeHost()
        {
            audio.bind(QHostAddress::LocalHost);
            listen(QHostAddress::LocalHost);
            connect(this, &QTcpServer::newConnection, this, [this]() {
                QTcpSocket* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                    if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) {
                        return;
                    }
                    const QByteArray request = socket->readAll();
                    requests.append(request.left(request.indexOf(" HTTP/")));
                    if (request.startsWith("DELETE")) {
                        answer(socket, "204 No Content\r\n\r\n");
                    }
                    else if (answers.isEmpty()) {
                        held = socket;
                    }
                    else {
                        answer(socket, answers.takeFirst());
                    }
                });
            });
        }

        static void answer(QTcpSocket* socket, const QByteArray& text)
        {
            socket->write("HTTP/1.1 " + text);
            socket->disconnectFromHost();
        }

        QByteArray accept(const QByteArray& headers = {}) const
        {
            return "204 No Content\r\nX-Remote-Ultra-Microphone: " + QByteArray::number(audio.localPort()) + "\r\n" + headers + "\r\n";
        }

        static QByteArray refuse(const QByteArray& status, const QByteArray& text)
        {
            return status + "\r\nContent-Length: " + QByteArray::number(text.size()) + "\r\n\r\n" + text;
        }

        // The sequence number of the next packet, 0 if it isn't one
        quint64 receive()
        {
            if (!QTest::qWaitFor([this]() { return audio.hasPendingDatagrams(); })) {
                return 0;
            }
            const QByteArray packet = audio.receiveDatagram().data();
            const bool valid = packet.size() > 36 && packet.startsWith("RUM1" + MicrophoneData::id(RIKEY));
            return valid ? qFromBigEndian<quint64>(packet.constData() + 12) : 0;
        }
    };

    struct Window
    {
        QString problem; // of the microphone
        int opened = 0;
        std::function<void(const QByteArray&)> deliver; // null while it is closed
        QList<State> states;
        QString notice;
        std::unique_ptr<MicrophoneWorker> worker;

        explicit Window(const FakeHost& host)
        {
            const MicrophoneSource source {
                [this](std::function<void(const QByteArray&)> callback) {
                    opened++;
                    if (problem.isEmpty()) {
                        deliver = callback;
                    }
                    return problem;
                },
                [this]() { deliver = nullptr; },
            };
            const QUrl url("http://127.0.0.1:" + QString::number(host.serverPort()));
            worker = std::make_unique<MicrophoneWorker>(url, QSslConfiguration(), QSslCertificate(), RIKEY, "microphone", source);
            QObject::connect(worker.get(), &MicrophoneWorker::changed, [this](State state, const QString& text) {
                states.append(state);
                notice = text;
            });
            worker->start();
        }

        State state() const { return states.isEmpty() ? State::Off : states.last(); }
    };
}

class TestMicrophone : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void cleanupTestCase()
    {
        QStandardPaths::setTestModeEnabled(false);
    }

    void packetMatchesTheVectorOfTheHost()
    {
        const QByteArray key = MicrophoneData::key(RIKEY);
        const QByteArray id = MicrophoneData::id(RIKEY);

        QCOMPARE(key.toHex(), QByteArray("09ac2a2a4e180f4002686f67ae654d52"));
        QCOMPARE(id.toHex(), QByteArray("df1cf843c5bf0883"));
        QCOMPARE(MicrophoneData::packet(key, id, 1, "test").toHex(),
                 QByteArray("52554d31" "df1cf843c5bf0883" "0000000000000001" "fa7d3b4e97165e086a88e4c82ddbc78a" "78521eca"));
    }

    void deviceName_data()
    {
        QTest::addColumn<QByteArray>("header");
        QTest::addColumn<QString>("name");
        QTest::newRow("missing") << QByteArray() << QString();
        QTest::newRow("plain") << QByteArray("CABLE%20Output (VB-Audio)") << "CABLE Output (VB-Audio)";
        QTest::newRow("accents") << QByteArray("Microfone%20do%20%C3%81udio") << "Microfone do Audio";
        QTest::newRow("control and bidirectional") << QByteArray("A%00%1B%E2%80%AEB") << "AB";
        QTest::newRow("line break") << QByteArray("A%0AB") << "A B";
        QTest::newRow("bad percent") << QByteArray("A%2") << QString();
        QTest::newRow("bad UTF-8") << QByteArray("A%FF") << QString();
        QTest::newRow("not encoded") << QByteArray("\xC3\x81") << QString();
        QTest::newRow("at the limit") << QByteArray("%41").repeated(100) << QString(100, 'A');
        QTest::newRow("cut") << QByteArray(300, 'A') << QString(100, 'A');
        QTest::newRow("too long") << QByteArray(301, 'A') << QString();
    }

    void deviceName()
    {
        QFETCH(QByteArray, header);
        QFETCH(QString, name);

        QCOMPARE(MicrophoneData::deviceName(header), name);
    }

    void staysOffUntilAsked()
    {
        FakeHost host;
        Window window(host);

        QCoreApplication::processEvents();

        QVERIFY(host.requests.isEmpty());
        QCOMPARE(window.opened, 0);
    }

    void sendsWholePacketsOnceTheHostAccepts()
    {
        FakeHost host;
        host.answers << host.accept("X-Remote-Ultra-Microphone-Device: CABLE%20Output\r\n");
        Window window(host);

        window.worker->setWanted(true);
        QTRY_COMPARE(window.state(), State::On);
        window.deliver(PACKET_SOUND.left(500));
        window.deliver(PACKET_SOUND + PACKET_SOUND.mid(500));

        QCOMPARE(host.receive(), quint64(1));
        QCOMPARE(host.receive(), quint64(2));
        QCOMPARE(host.requests, QByteArrayList { "POST /remote-ultra/microphone" });
        QCOMPARE(window.states, (QList<State> { State::Starting, State::On }));
        QVERIFY(window.notice.endsWith("CABLE Output"));
    }

    void sequenceGoesOnAfterOffAndOn()
    {
        FakeHost host;
        host.answers << host.accept() << host.accept();
        Window window(host);
        window.worker->setWanted(true);
        QTRY_COMPARE(window.state(), State::On);
        window.deliver(PACKET_SOUND);
        QCOMPARE(host.receive(), quint64(1));

        const auto late = window.deliver;
        window.worker->setWanted(false);
        QCOMPARE(window.state(), State::Off);
        QVERIFY(!window.deliver);
        late(PACKET_SOUND);
        QTRY_COMPARE(host.requests.size(), 2);
        QVERIFY(!host.audio.hasPendingDatagrams());
        window.worker->setWanted(true);
        QTRY_COMPARE(window.state(), State::On);
        window.deliver(PACKET_SOUND);

        QCOMPARE(host.receive(), quint64(2));
        QCOMPARE(host.requests, (QByteArrayList { "POST /remote-ultra/microphone", "DELETE /remote-ultra/microphone",
                                                  "POST /remote-ultra/microphone" }));
    }

    void refusalNeverOpensTheMicrophone_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QString>("notice");
        const QString none = "The host does not accept a microphone";
        QTest::newRow("no device") << FakeHost::refuse("501 Not Implemented", "Install VB-CABLE.\nThen try again.")
                                   << "Install VB-CABLE. Then try again.";
        QTest::newRow("no permission") << FakeHost::refuse("403 Forbidden", "Not\x1B allowed") << "Not allowed";
        QTest::newRow("in use, no text") << FakeHost::refuse("409 Conflict", "")
                                         << "Another client is using the microphone of the host";
        QTest::newRow("long text") << FakeHost::refuse("501 Not Implemented", QByteArray(4000, 'a')) << QString(300, 'a');
        QTest::newRow("stock host") << FakeHost::refuse("404 Not Found", "<root/>") << none;
        QTest::newRow("no port") << QByteArray("204 No Content\r\n\r\n") << none;
        QTest::newRow("bad port") << QByteArray("204 No Content\r\nX-Remote-Ultra-Microphone: 65536\r\n\r\n") << none;
    }

    void refusalNeverOpensTheMicrophone()
    {
        QFETCH(QByteArray, answer);
        QFETCH(QString, notice);
        FakeHost host;
        host.answers << answer;
        Window window(host);

        window.worker->setWanted(true);
        QTRY_COMPARE(window.state(), State::Off);

        QCOMPARE(window.notice, notice);
        QCOMPARE(window.opened, 0);
    }

    void refusalWhileItIsOnTurnsItOff()
    {
        FakeHost host;
        host.answers << host.accept() << host.accept() << FakeHost::refuse("403 Forbidden", "No longer allowed.");
        Window window(host);
        window.worker->m_CheckMs = 1;

        window.worker->setWanted(true);
        QTRY_COMPARE(host.requests.size(), 4);

        QCOMPARE(host.requests, (QByteArrayList { "POST /remote-ultra/microphone", "POST /remote-ultra/microphone",
                                                  "POST /remote-ultra/microphone", "DELETE /remote-ultra/microphone" }));
        QCOMPARE(window.states, (QList<State> { State::Starting, State::On, State::Off }));
        QCOMPARE(window.notice, QString("No longer allowed."));
        QCOMPARE(window.opened, 1);
        QVERIFY(!window.deliver);
    }

    void turnedOffDuringACheckTellsTheHostAfterIt()
    {
        FakeHost host;
        host.answers << host.accept() << FakeHost::refuse("503 Service Unavailable", "Busy."); // which changes nothing
        Window window(host);
        window.worker->m_CheckMs = 1;

        window.worker->setWanted(true);
        QTRY_VERIFY(host.held); // the third request

        QCOMPARE(window.state(), State::On);
        window.worker->setWanted(false);
        QCOMPARE(window.state(), State::Off);
        QVERIFY(!window.deliver);
        QCOMPARE(host.requests.size(), 3);
        FakeHost::answer(host.held, host.accept());
        QTRY_COMPARE(host.requests.size(), 4);
        QCOMPARE(host.requests.last(), QByteArray("DELETE /remote-ultra/microphone"));
    }

    void microphoneThatDoesNotOpenIsReturnedToTheHost()
    {
        FakeHost host;
        host.answers << host.accept();
        Window window(host);
        window.problem = "No microphone";

        window.worker->setWanted(true);

        QTRY_COMPARE(host.requests.size(), 2);
        QCOMPARE(host.requests.last(), QByteArray("DELETE /remote-ultra/microphone"));
        QCOMPARE(window.state(), State::Off);
        QCOMPARE(window.notice, QString("No microphone"));
    }

    void turnedOffWhileTheHostIsAskedNeverOpens()
    {
        FakeHost host;
        Window window(host);
        window.worker->setWanted(true);
        QTRY_VERIFY(host.held);

        window.worker->setWanted(false);

        QTRY_COMPARE(host.requests.size(), 2);
        QCOMPARE(host.requests.last(), QByteArray("DELETE /remote-ultra/microphone"));
        QCOMPARE(window.state(), State::Off);
        QCOMPARE(window.opened, 0);
    }

    void secondWindowIsToldAboutTheFirst()
    {
        FakeHost host;
        host.answers << host.accept();
        Window first(host);
        Window second(host);
        first.worker->setWanted(true);
        QTRY_COMPARE(first.state(), State::On);

        second.worker->setWanted(true);

        QCOMPARE(second.states, (QList<State> { State::Starting, State::Off }));
        QCOMPARE(second.notice, QString("The microphone is on in another window"));
        first.worker->setWanted(false);
        QTRY_COMPARE(host.requests.size(), 2);
        QCOMPARE(host.requests.last(), QByteArray("DELETE /remote-ultra/microphone"));
    }

    void hostThatDoesNotAnswerIsReported()
    {
        FakeHost host;
        Window window(host);
        host.close();

        window.worker->setWanted(true);
        QTRY_COMPARE(window.states, (QList<State> { State::Starting, State::Off }));

        QCOMPARE(window.notice, QString("The host did not answer about the microphone"));
        QCOMPARE(window.opened, 0);
    }

    void askingForTheStateItHasChangesNothing()
    {
        FakeHost host;
        Window window(host);

        window.worker->setWanted(false);

        QVERIFY(window.states.isEmpty());
    }

    void overlayShowsANoticeForAWhile()
    {
        Microphone microphone(new MicrophoneWorker(QUrl(), QSslConfiguration(), QSslCertificate(), RIKEY, "overlay", {}));
        QCOMPARE(microphone.overlayText(0), QString());

        microphone.setNotice("Turned off");

        QCOMPARE(microphone.overlayText(1000), QString("Turned off"));
        QCOMPARE(microphone.overlayText(1000 + Microphone::NOTICE_MS - 1), QString("Turned off"));
        QCOMPARE(microphone.overlayText(1000 + Microphone::NOTICE_MS), QString());
    }

    void overlayShowsTheMicrophoneWhileItIsOn()
    {
        FakeHost host;
        host.answers << host.accept("X-Remote-Ultra-Microphone-Device: Cable\r\n");
        const QUrl url("http://127.0.0.1:" + QString::number(host.serverPort()));
        const MicrophoneSource source { [](std::function<void(const QByteArray&)>) { return QString(); }, []() {} };
        Microphone microphone(new MicrophoneWorker(url, QSslConfiguration(), QSslCertificate(), RIKEY, "overlay", source));

        microphone.setWanted(true);
        QTRY_COMPARE(microphone.state(), State::On);

        QVERIFY(microphone.overlayText(0).startsWith("Microphone on\n"));
        QVERIFY(microphone.overlayText(0).endsWith("Cable"));
        QCOMPARE(microphone.overlayText(Microphone::NOTICE_MS), QString("Microphone on"));
        microphone.setWanted(false);
        QTRY_COMPARE(microphone.state(), State::Off);
        QCOMPARE(microphone.overlayText(0), QString());
    }
};

REGISTER_TEST(TestMicrophone)
#include "tst_microphone.moc"
