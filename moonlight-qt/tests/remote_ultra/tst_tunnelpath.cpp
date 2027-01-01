// When the client opens a tunnel and what it does with it. The library is a stand-in, the mailbox and the host are in this process
#include "accountmailbox.h"
#include "faketunnel.h"
#include "runner.h"
#include "backend/nvcomputer.h"
#include "remote_ultra/connectionpath.h"
#include "remote_ultra/tunnelpath.h"
#include "settings/streamingpreferences.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <algorithm>
#include <memory>

using namespace AccountFormat;

namespace
{
const char* const SETTING = "account-tunnel";

// Some lists of the vectors are wrong
QJsonObject readable(const QByteArray& list)
{
    try {
        return readList(list);
    } catch (const Refusal&) {
        return {};
    }
}

std::string text(const Secret& bytes)
{
    return bytes.toHex().toStdString();
}

std::string text(const tunnel::Key& key)
{
    return text(QByteArray(reinterpret_cast<const char*>(key.data()), qsizetype(key.size())));
}
}

class TestTunnelPath : public QObject
{
    Q_OBJECT

    QTemporaryDir m_Dir;
    QString m_Name;
    std::unique_ptr<FakeMailbox> m_Mailbox;
    std::unique_ptr<TunnelPath> m_Path;
    std::optional<bool> m_Online;
    qint64 m_Steady = 0;
    QList<NvAddress> m_Added;
    NvAddress m_ActiveAddress;
    bool m_Pins = true;

    // The vectors have a computer, "desk", and this client, "laptop"
    Secret m_HostDevice, m_HostKey;
    QJsonObject m_Host;
    QList<QJsonObject> m_Rings;
    QJsonObject m_Answer;

    QSslCertificate certificate() const
    {
        return QSslCertificate(QByteArray::fromBase64(m_Host["certificate"].toString().toLatin1()), QSsl::Der);
    }

    QByteArray fingerprints() const { return fingerprint(m_Host["certificate"].toString()).toLatin1(); }

    TunnelPath::Config config()
    {
        TunnelPath::Config config;
        config.mailbox = m_Mailbox->url();
        config.setting = SETTING;
        config.now = [] { return qint64(1800000000); };
        config.steady = [this] { return m_Steady; };
        config.isOnline = [this](const QSslCertificate&) { return m_Online; };
        config.isAt = [this](const QSslCertificate&, const NvAddress& address) { return address == m_ActiveAddress; };
        config.addHost = [this](const QSslCertificate& added, const QString& name, const QList<NvAddress>& addresses) {
            if (added == certificate() && name == "desk") {
                m_Added += addresses;
                m_ActiveAddress = addresses.first();
            }
            return m_Pins;
        };
        return config;
    }

    // Until the host answered and the library looks for a path
    void start()
    {
        m_Path->open(certificate());
        QTRY_VERIFY(FakeTunnel::last && FakeTunnel::last->state == tunnel::State::probing);
    }

    void openOne()
    {
        const auto added = m_Added.size();
        start();
        FakeTunnel::last->change(tunnel::State::open);
        QTRY_COMPARE(m_Added.size(), added + 1);
    }

    // For an attempt that never reaches the host
    void waitForAMiss(int created)
    {
        QTRY_VERIFY(FakeTunnel::created == created && !FakeTunnel::last);
        QCoreApplication::processEvents();
    }

    void refuse(QSignalSpy& failed)
    {
        const auto before = failed.size();
        QTRY_VERIFY(FakeTunnel::last && FakeTunnel::last->state == tunnel::State::probing);
        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::no_path);
        QTRY_COMPARE(failed.size(), before + 1);
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
        m_Name = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName("remote-ultra-tests");
        QCoreApplication::setApplicationName("tunnelpath");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.path());
        const QJsonObject sample = vectors("tunnel");
        const QJsonObject ring = sample["ring"].toObject(), answer = sample["answer"].toObject(), keys = sample["keys"].toObject();
        m_HostDevice = bytes(ring, "private");
        m_HostKey = bytes(keys, "host");
        // One list of the vectors has both devices
        const QJsonObject lists = vectors("list")["lists"].toObject();
        for (auto it = lists.begin(); it != lists.end() && m_Host.isEmpty(); ++it) {
            const QByteArray list = it.value().toString().toUtf8();
            const QJsonObject host = deviceOf(readable(list), answer["sender"].toString());
            if (!host.isEmpty() && !deviceOf(readable(list), ring["sender"].toString()).isEmpty()) {
                m_Host = host;
                QSettings().setValue(SETTING, write({ { "device", answer["private"] }, { "seed", QString(64, '0') },
                                                      { "list", QString::fromLatin1(list.toBase64()) }, { "signature", QString(128, '0') } }));
            }
        }
        QVERIFY(!m_Host.isEmpty());
    }

    void cleanupTestCase()
    {
        QCoreApplication::setOrganizationName(QString());
        QCoreApplication::setApplicationName(m_Name);
    }

    void init()
    {
        StreamingPreferences::get()->contactInternet = true;
        m_Mailbox = std::make_unique<FakeMailbox>();
        m_Mailbox->members.insert(m_Host["topic"].toString(), [this](const QByteArray& envelope) {
            const Opened opened = openDevice(m_HostDevice, envelope);
            const QJsonObject ring = parse(opened.text);
            m_Rings.append(ring);
            QJsonObject answer = m_Answer;
            answer["reply_to"] = ring["id"];
            return sealDevice(m_HostDevice, raw(opened.sender), write(answer));
        });
        FakeTunnel::candidates = { { "203.0.113.7", 51234 } };
        FakeTunnel::created = 0;
        m_Online = false;
        m_Steady = 1000;
        m_Added.clear();
        m_ActiveAddress = NvAddress();
        m_Pins = true;
        m_Rings.clear();
        m_Answer = { { "code", "ring_ok" }, { "list_version", 5 }, { "network", "" }, { "addresses", QJsonArray() },
                     { "tunnel", QJsonObject { { "key", hex(publicOf(KeyType::Agree, m_HostKey)) },
                                               { "candidates", QJsonArray { QJsonObject { { "ip", "198.51.100.9" }, { "port", 40000 } } } } } } };
        m_Path = std::make_unique<TunnelPath>(config());
    }

    void cleanup()
    {
        m_Path.reset();
        m_Mailbox.reset();
        StreamingPreferences::get()->contactInternet = true;
    }

    void keysAreThoseOfTheFormat()
    {
        const QJsonObject keys = vectors("tunnel")["keys"].toObject();
        const auto made = [&](const char* mine, const char* theirs) {
            const TunnelKeys result = tunnelKeys(bytes(keys, mine), bytes(keys, theirs), bytes(keys, "client_public"), bytes(keys, "host_public"),
                                                 bytes(keys, "client_device"), bytes(keys, "host_device"));
            return QStringList { hex(result.client), hex(result.host) };
        };
        const QStringList expected { keys["from_client"].toString(), keys["from_host"].toString() };

        QCOMPARE(made("client", "host_public"), expected);
        QCOMPARE(made("host", "client_public"), expected);
    }

    void vectorsOfTheMessagesOpen()
    {
        for (const char* name : { "ring", "answer" }) {
            const QJsonObject row = vectors("tunnel")[QLatin1String(name)].toObject();
            const Opened opened = openDevice(bytes(row, "private"), bytes(row, "envelope"));
            QCOMPARE(opened.sender, row["sender"].toString());
            QCOMPARE(QString::fromUtf8(opened.text), row["text"].toString());
        }
    }

    void ringOffersTheTunnel()
    {
        start();

        QCOMPARE(m_Rings.size(), 1);
        QCOMPARE(m_Rings[0]["type"].toString(), QString("ring"));
        const QJsonObject offer = m_Rings[0]["tunnel"].toObject();
        QCOMPARE(offer["candidates"].toArray(), QJsonArray({ QJsonObject { { "ip", "203.0.113.7" }, { "port", 51234 } } }));
        QCOMPARE(offer["ports"].toObject(), QJsonObject({ { "http", 50001 }, { "https", 50002 }, { "rtsp", 50003 },
                                                          { "video", 50004 }, { "control", 50005 }, { "audio", 50006 } }));
    }

    void bothSidesHaveTheSameKeys()
    {
        start();

        const QByteArray client = raw(m_Rings[0]["tunnel"].toObject()["key"].toString());
        const TunnelKeys keys = tunnelKeys(m_HostKey, client, client, publicOf(KeyType::Agree, m_HostKey),
                                           raw(vectors("tunnel")["ring"].toObject()["sender"].toString()), publicOf(KeyType::Agree, m_HostDevice));
        QCOMPARE(text(FakeTunnel::last->send), text(keys.client));
        QCOMPARE(text(FakeTunnel::last->receive), text(keys.host));
        QCOMPARE(FakeTunnel::last->peer.size(), size_t(1));
        QCOMPARE(FakeTunnel::last->peer[0].ip, std::string("198.51.100.9"));
    }

    void openTunnelBecomesAnAddressOfTheComputer()
    {
        openOne();

        QCOMPARE(m_Added, QList<NvAddress>({ NvAddress(QString("127.0.0.1"), 50001) }));
        QVERIFY(TunnelPath::owns("127.0.0.1", 50001));
        QVERIFY(!TunnelPath::owns("127.0.0.1", 47989));
        QVERIFY(!TunnelPath::owns("192.168.1.9", 50001));
        QCOMPARE(TunnelPath::openComputers(), fingerprints());
    }

    void addressOfATunnelIsNotTheLocalNetwork()
    {
        openOne();

        QCOMPARE(int(ConnectionPath::probe("127.0.0.1", 50001).kind), int(ConnectionPath::Kind::Tunnel));
    }

    void microphoneGoesThroughTheTunnel()
    {
        openOne();

        QCOMPARE(TunnelPath::port(QUrl("https://127.0.0.1:50002/x"), 48000), quint16(50006));
        QCOMPARE(TunnelPath::port(QUrl("https://192.168.1.9:50002/x"), 48000), quint16(48000));
    }

    void computerWithAnotherCertificateGetsNoTunnel()
    {
        m_Pins = false;

        openOne();

        QTRY_VERIFY(!FakeTunnel::last);
    }

    void computerThatAnswersDirectlyIsNotInTheVariable()
    {
        openOne();

        m_ActiveAddress = NvAddress(QString("192.168.1.9"), 47989);

        QCOMPARE(TunnelPath::openComputers(), QByteArray());
    }

    void nothingWithout_data()
    {
        QTest::addColumn<QString>("mailbox");
        QTest::addColumn<QString>("stun");
        QTest::addColumn<bool>("internet");
        QTest::addColumn<bool>("online");
        QTest::newRow("a mailbox") << "" << "stun.invalid:3478" << true << false;
        QTest::newRow("a STUN server") << "https://mailbox.invalid" << "" << true << false;
        QTest::newRow("a valid STUN server") << "https://mailbox.invalid" << "stun.invalid" << true << false;
        QTest::newRow("contact with the internet") << "http://ours" << "" << false << false;
        QTest::newRow("need") << "http://ours" << "" << true << true;
    }

    void nothingWithout()
    {
        QFETCH(QString, mailbox);
        QFETCH(QString, stun);
        QFETCH(bool, internet);
        QFETCH(bool, online);
        TunnelPath::Config other = config();
        other.mailbox = mailbox.startsWith("http:") ? m_Mailbox->url() : QUrl(mailbox);
        other.stun = stun;
        m_Path = std::make_unique<TunnelPath>(other);
        StreamingPreferences::get()->contactInternet = internet;
        m_Online = online;

        m_Path->open(certificate());
        m_Path->openAgain(fingerprints());
        m_Path.reset(); // waits for what it started

        QCOMPARE(FakeTunnel::created, 0);
        QCOMPARE(m_Mailbox->connections, 0);
    }

    void asksOnlyPublicStunServers()
    {
        const auto servers = TunnelPath::stunServers({ QHostAddress("127.0.0.1"), QHostAddress("::1"), QHostAddress("203.0.113.7"),
                                                       QHostAddress("203.0.113.8") }, 3478);

        QCOMPARE(int(servers.size()), 1);
        QCOMPARE(QString::fromStdString(servers[0].ip), QString("203.0.113.7"));
        QCOMPARE(int(servers[0].port), 3478);
    }

    void launchedProcessReplacesATunnelThatEnded()
    {
        m_Path->openAgain(fingerprints());
        QTRY_VERIFY(FakeTunnel::last && FakeTunnel::last->state == tunnel::State::probing);
        FakeTunnel::last->change(tunnel::State::open);
        QTRY_COMPARE(m_Added.size(), 1);
        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::silent);
        QTRY_VERIFY(!FakeTunnel::last);

        m_Steady += 60;
        m_Path->retry();

        QTRY_COMPARE(m_Rings.size(), 2);
    }

    void launchedProcessLooksAgainAfterItsComputerWasOnline()
    {
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        m_Path->openAgain(fingerprints());
        refuse(failed);
        m_Online = true;
        m_Steady += 60;
        m_Path->retry();

        m_Online = false;
        m_Steady += 60;
        m_Path->retry();

        QTRY_COMPARE(m_Rings.size(), 2);
    }

    void waitsForTheSavedAddresses()
    {
        m_Online = std::nullopt;
        m_Path->open(certificate());
        QCoreApplication::processEvents();
        QCOMPARE(FakeTunnel::created, 0);

        m_Online = false;
        m_Path->wentOffline(certificate());

        QTRY_COMPARE(m_Rings.size(), 1);
    }

    void offlineComputerThatNobodyAskedForGetsNone()
    {
        m_Path->wentOffline(certificate());
        m_Path.reset();

        QCOMPARE(FakeTunnel::created, 0);
    }

    void waitsForTheMinute()
    {
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        m_Path->open(certificate());
        refuse(failed);

        m_Steady += 59;
        m_Path->open(certificate());
        m_Path->retry();
        QCOMPARE(FakeTunnel::created, 1);
        m_Steady += 1;
        m_Path->retry();

        QTRY_COMPARE(m_Rings.size(), 2);
    }

    void networksThatRefuseGetOneMoreAttempt()
    {
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        m_Path->open(certificate());
        refuse(failed);
        m_Steady += 60;
        m_Path->retry();
        refuse(failed);

        m_Steady += 600;
        m_Path->retry();

        QCOMPARE(FakeTunnel::created, 2);
    }

    void launchedProcessGoesOnTrying()
    {
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        m_Path->openAgain(fingerprints());
        for (int i = 0; i < 3; i++) {
            refuse(failed);
            m_Steady += 60;
            m_Path->retry();
        }

        QTRY_COMPARE(m_Rings.size(), 4);
    }

    void computerThatCameBackGetsNoMoreAttempts()
    {
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        m_Path->open(certificate());
        refuse(failed);

        m_Online = true;
        m_Steady += 60;
        m_Path->retry();

        QCOMPARE(FakeTunnel::created, 1);
    }

    void attemptWithoutANetworkIsRepeatedSoon()
    {
        FakeTunnel::candidates.clear(); // no STUN server answered
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        m_Path->open(certificate());
        waitForAMiss(1);

        int created = 1;
        for (const int wait : { 5, 10, 20, 40, 80, 160, 300, 300 }) {
            m_Steady += wait - 1;
            m_Path->retry();
            QCOMPARE(FakeTunnel::created, created);
            m_Steady += 1;
            m_Path->retry();
            waitForAMiss(++created);
        }

        QVERIFY(failed.isEmpty()); // it says nothing about the networks
        QVERIFY(!TunnelPath::refused(certificate()));
        QVERIFY(m_Rings.isEmpty());
    }

    void attemptThatFoundNobodyIsRepeatedSoon()
    {
        const auto members = std::exchange(m_Mailbox->members, {});
        m_Path->open(certificate());
        waitForAMiss(1);
        m_Mailbox->members = members;

        m_Steady += 5;
        m_Path->retry();

        QTRY_COMPARE(m_Rings.size(), 1);
    }

    void attemptThatMayHaveArrivedCounts()
    {
        m_Mailbox->members.clear();
        m_Mailbox->members.insert(m_Host["topic"].toString(), [](const QByteArray&) { return QByteArray(); }); // 504
        m_Path->open(certificate());
        waitForAMiss(1);

        m_Steady += 59;
        m_Path->retry();

        QCOMPARE(FakeTunnel::created, 1);
    }

    void attemptWithoutAnAnswerIsRepeatedSoonOnce()
    {
        m_Mailbox->drops = true;
        m_Path->open(certificate());
        waitForAMiss(1);
        m_Steady += 9;
        m_Path->retry();
        QCOMPARE(FakeTunnel::created, 1);
        m_Steady += 1;
        m_Path->retry();
        waitForAMiss(2);

        m_Steady += 59;
        m_Path->retry();
        QCOMPARE(FakeTunnel::created, 2);
        m_Steady += 1;
        m_Path->retry();
        waitForAMiss(3);
    }

    void answerAllowsAnotherSoonAttempt()
    {
        m_Mailbox->drops = true;
        m_Path->open(certificate());
        waitForAMiss(1);
        m_Mailbox->drops = false;
        const QJsonObject answer = std::exchange(m_Answer, { { "code", "limited" } });
        m_Steady += 10;
        m_Path->retry();
        waitForAMiss(2);
        m_Mailbox->drops = true;
        m_Steady += 60;
        m_Path->retry();
        waitForAMiss(3);
        m_Mailbox->drops = false;
        m_Answer = answer;

        m_Steady += 10;
        m_Path->retry();

        QTRY_COMPARE(m_Rings.size(), 2);
    }

    void tunnelThatOpenedLiftsTheLimit()
    {
        openOne();
        m_Online = true;
        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::moved);
        QTRY_VERIFY(!FakeTunnel::last);

        m_Online = false;
        m_Path->open(certificate());

        QTRY_COMPARE(m_Rings.size(), 2);
    }

    void tunnelThatNobodyUsedKeepsTheLimit()
    {
        openOne();
        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::silent);
        QTRY_VERIFY(!FakeTunnel::last);

        m_Path->open(certificate());

        QCOMPARE(FakeTunnel::created, 1);
    }

    void closingForgetsWhatWaits()
    {
        FakeTunnel::candidates.clear();
        m_Path->open(certificate());
        waitForAMiss(1);

        m_Path->closeAll();
        m_Steady += 600;
        m_Path->retry();

        QCOMPARE(FakeTunnel::created, 1);
    }

    void launchedProcessDoesNotWaitForOtherAddresses()
    {
        m_Online = std::nullopt;

        m_Path->openAgain("junk,," + fingerprints() + ",00");

        QTRY_COMPARE(m_Rings.size(), 1);
    }

    void failureOfTheNetworksIsExplained()
    {
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        start();

        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::no_path);

        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed[0][1].toInt(), int(tunnel::End::no_path));
        QVERIFY(TunnelPath::refused(certificate()));
        QVERIFY(m_Added.isEmpty());
        const ConnectionPath path { ConnectionPath::Kind::NotReachable, {}, true };
        QCOMPARE(path.explanation("1;v4=unmapped;v6=none"), QString("These two networks let no direct connection through. Another attempt may work; a VPN does."));
    }

    void hostWithoutATunnelIsNoFailure_data()
    {
        QTest::addColumn<QJsonValue>("tunnel");
        const QString key(64, 'a');
        const QJsonObject good { { "ip", "198.51.100.9" }, { "port", 40000 } };
        QTest::newRow("older, off or full") << QJsonValue(QJsonValue::Undefined);
        QTest::newRow("no object") << QJsonValue("x");
        QTest::newRow("no key") << QJsonValue(QJsonObject { { "candidates", QJsonArray { good } } });
        QTest::newRow("no candidates") << QJsonValue(QJsonObject { { "key", key }, { "candidates", QJsonArray() } });
        QTest::newRow("too many") << QJsonValue(QJsonObject { { "key", key }, { "candidates", QJsonArray { good, good, good, good, good } } });
        QTest::newRow("a name") << QJsonValue(QJsonObject { { "key", key }, { "candidates", QJsonArray { QJsonObject { { "ip", "example.com" }, { "port", 40000 } } } } });
        QTest::newRow("a wrong port") << QJsonValue(QJsonObject { { "key", key }, { "candidates", QJsonArray { QJsonObject { { "ip", "198.51.100.9" }, { "port", 70000 } } } } });
        QTest::newRow("a key of low order") << QJsonValue(QJsonObject { { "key", QString(64, '0') }, { "candidates", QJsonArray { good } } });
    }

    void hostWithoutATunnelIsNoFailure()
    {
        QFETCH(QJsonValue, tunnel);
        m_Answer["tunnel"] = tunnel;
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);

        m_Path->open(certificate());

        QTRY_VERIFY(m_Rings.size() == 1 && !FakeTunnel::last);
        QVERIFY(failed.isEmpty());
        QVERIFY(!TunnelPath::refused(certificate()));
    }

    void endedTunnelIsALostConnection()
    {
        openOne();
        QVERIFY(!TunnelPath::lost("127.0.0.1", 50001));

        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::moved);

        QVERIFY(TunnelPath::lost("127.0.0.1", 50001)); // before the main thread hears of it
        QTRY_VERIFY(!FakeTunnel::last);
        QVERIFY(TunnelPath::lost("127.0.0.1", 50001));
        QCOMPARE(TunnelPath::openComputers(), fingerprints()); // so that the next process opens one
    }

    void tunnelThatTheHostClosedIsNotLost()
    {
        openOne();

        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::closed);

        QTRY_VERIFY(!FakeTunnel::last);
        QVERIFY(!TunnelPath::lost("127.0.0.1", 50001));
    }

    void computerWithoutASavedAddressSurvivesARestart()
    {
        QSettings settings(m_Dir.filePath("computer.ini"), QSettings::IniFormat);
        settings.setValue("hostname", "desk");
        settings.setValue("srvcert", certificate().toPem());
        NvComputer computer(settings);

        TunnelPath::giveAddress(computer);

        QCOMPARE(computer.uniqueAddresses().size(), 1);
        const QString address = computer.uniqueAddresses().first().address();
        QVERIFY(QHostAddress(address).isLoopback());
        QVERIFY(address != "127.0.0.1" && address != "::1"); // which a user may type
        QCOMPARE(computer.serverCert, certificate()); // what the account finds it by
        computer.serialize(settings, false);
        for (const char* address : { "localaddress", "remoteaddress", "ipv6address", "manualaddress" }) {
            QVERIFY2(settings.value(address).toString().isEmpty(), address);
        }
    }

    void computerWithASavedAddressKeepsOnlyThat()
    {
        QSettings settings(m_Dir.filePath("other.ini"), QSettings::IniFormat);
        settings.setValue("manualaddress", "192.0.2.7");
        NvComputer computer(settings);

        TunnelPath::giveAddress(computer);

        QCOMPARE(computer.uniqueAddresses(), QVector<NvAddress>({ NvAddress(QString("192.0.2.7"), 47989) }));
    }

    void closingEndsAnOpenTunnel()
    {
        openOne();

        m_Path->closeAll();

        QTRY_VERIFY(!FakeTunnel::last);
        QVERIFY(!TunnelPath::lost("127.0.0.1", 50001));
    }

    void tunnelEndsWhenContactWithTheInternetIsTurnedOff()
    {
        openOne();
        m_Path->internetChanged();
        QVERIFY(FakeTunnel::last);

        StreamingPreferences::get()->contactInternet = false;
        m_Path->internetChanged();

        QTRY_VERIFY(!FakeTunnel::last);
    }

    void closingEndsAnAttempt()
    {
        QSignalSpy failed(m_Path.get(), &TunnelPath::failed);
        start();

        m_Path->closeAll();

        QTRY_VERIFY(!FakeTunnel::last);
        QVERIFY(failed.isEmpty() && m_Added.isEmpty());
    }

    void closingWhileTheAddressesAreAskedSendsNothing()
    {
        m_Path->open(certificate());
        m_Path->closeAll(); // what the other thread made waits for this one

        QTRY_VERIFY(FakeTunnel::created == 1 && !FakeTunnel::last);
        QVERIFY(m_Rings.isEmpty());
    }

    void closingDropsTheQuestionToTheHost()
    {
        m_Mailbox->onRequest = [this](QByteArray&) { m_Path->closeAll(); };

        m_Path->open(certificate());

        QTRY_COMPARE(m_Rings.size(), 1);
        QTRY_VERIFY(!FakeTunnel::last);
        QVERIFY(m_Added.isEmpty());
    }

    void newTunnelReplacesTheOneThatEnded()
    {
        openOne();
        FakeTunnel::last->change(tunnel::State::ended, tunnel::End::silent);
        QTRY_VERIFY(!FakeTunnel::last);
        m_Steady += 60;

        openOne();

        QVERIFY(TunnelPath::owns("127.0.0.1", 50011));
        QVERIFY(!TunnelPath::owns("127.0.0.1", 50001));
    }
};

REGISTER_TEST(TestTunnelPath)

#include "tst_tunnelpath.moc"
