// The host on this computer: a stand-in for the system and a server in place of the host. Nothing real is started or asked
#include "certificates.h"
#include "fakehost.h"
#include "runner.h"
#include "remote_ultra/thiscomputer.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <atomic>
#include <memory>

using Result = HostControl::Result;
using State = HostToggle::State;

class TestThisComputer : public QObject
{
    Q_OBJECT

    // What the system would do. Used on other threads
    struct System
    {
        std::atomic<State> state { State::On };
        std::atomic_bool running { true };
        std::atomic_bool stock { false };
        std::atomic<Result> result { Result::Done };
        std::atomic_int turnedOn { 0 };
        std::atomic_int allowed { 0 };
        std::atomic_bool replaced { false };
        std::atomic_bool knowsTheApp { true };
    };

    KeyPair m_Keys = newKeyPair();
    QSslCertificate m_Certificate = certificate(m_Keys, 1);
    std::unique_ptr<QTemporaryDir> m_Dir;
    std::unique_ptr<FakeHost> m_Host;
    std::shared_ptr<System> m_System;
    QMap<QByteArray, QByteArray> m_Answers; // by request line: the body of a 200, or a status

    void writeLink(const QUrl& url, const QSslCertificate& certificate)
    {
        QFile file(m_Dir->filePath("app_link.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject { { "url", url.toString() }, { "certificate", QString::fromLatin1(certificate.toPem()) } }).toJson());
    }

    HostActions actions(bool asksToAllow = false)
    {
        HostActions actions;
        const auto system = m_System; // shared: a thread may outlive the test
        actions.status = [system] { return HostControl::Status { system->state, system->running }; };
        actions.isStockActive = [system] { return system->stock.load(); };
        actions.turnOn = [system](bool replace, const QByteArray&) {
            system->turnedOn++;
            system->replaced = replace;
            if (system->result == Result::Done) {
                system->state = State::On;
                system->running = true;
            }
            return system->result.load();
        };
        actions.turnOff = [system] {
            system->state = State::Off;
            system->running = false;
            return system->result.load();
        };
        actions.allow = [system](const QByteArray&) {
            system->allowed++;
            system->knowsTheApp = system->result == Result::Done;
            return system->result.load();
        };
        actions.asksToAllow = asksToAllow;
        return actions;
    }

    // The JSON of the last request with this line
    QJsonObject sent(const QByteArray& line) const
    {
        QJsonObject body;
        for (const FakeHost::Request& request : m_Host->requests) {
            if (request.line == line) {
                body = QJsonDocument::fromJson(request.body).object();
            }
        }
        return body;
    }

private slots:
    void init()
    {
        m_Dir = std::make_unique<QTemporaryDir>();
        m_System = std::make_shared<System>();
        m_Host = std::make_unique<FakeHost>();
        m_Host->certificate = m_Certificate;
        m_Host->key = privateKey(m_Keys);
        m_Answers = {
            { "GET /api/remote-ultra/password", "{\"status\":true,\"username\":\"maria\",\"streaming\":false}" },
            { "GET /api/pin", "{\"pairings\":[{\"id\":\"p1\",\"name\":\"La\\u202eptop\",\"address\":\"192.0.2.7\",\"invitation\":false,\"paired_as\":null}]}" },
            { "GET /api/clients/list", "{\"named_certs\":[{\"name\":\"\",\"uuid\":\"d1\",\"enabled\":true,\"access\":\"view\",\"expires_at\":0,\"expired\":false}]}" },
        };
        m_Host->onRequest = [this](const FakeHost::Request& request) {
            if (!m_System->knowsTheApp) {
                return FakeHost::answer("401 Unauthorized", "WWW-Authenticate: Basic realm=\"Sunshine\", charset=\"UTF-8\"\r\n");
            }
            const QByteArray answer = m_Answers.value(request.line, "404 Not Found");
            return answer.startsWith('{') ? FakeHost::answer("200 OK", "Content-Type: application/json\r\n", answer) : FakeHost::answer(answer, {});
        };
        writeLink(m_Host->url(), m_Certificate);
    }

    void keyIsNewEachTimeAndTheHostKnowsItsHash()
    {
        HostLink link(m_Dir->path());
        QVERIFY(link.keyHash() != HostLink(m_Dir->path()).keyHash());

        int status = -1;
        link.request("GET", "/api/pin", {}, [&status](int code, const QJsonObject&) { status = code; });
        QTRY_COMPARE(status, 200);
        static const QRegularExpression header("\r\nauthorization: bearer ([0-9a-f]{64})(\r\n|$)", QRegularExpression::CaseInsensitiveOption);
        const auto match = header.match(QString::fromLatin1(m_Host->requests.first().head));
        QVERIFY(match.hasMatch());
        QCOMPARE(QCryptographicHash::hash(match.captured(1).toLatin1(), QCryptographicHash::Sha256).toHex(), link.keyHash());
    }

    // The host's test has the same one
    void hashIsThatOfTheHost()
    {
        QCOMPARE(QCryptographicHash::hash(QByteArray(64, '0'), QCryptographicHash::Sha256).toHex(),
                 QByteArray("60e05bd1b195af2f94112fa7197a5c88289058840ce7c6df9693756bc6250f55"));
    }

    void keyGoesOnlyToTheCertificateOfTheHost_data()
    {
        QTest::addColumn<QString>("link");
        QTest::newRow("another certificate") << "other";
        QTest::newRow("without TLS") << "http";
        QTest::newRow("no certificate") << "none";
        QTest::newRow("no file") << "missing";
    }

    void keyGoesOnlyToTheCertificateOfTheHost()
    {
        QFETCH(QString, link);
        if (link == "http") {
            m_Host->certificate = QSslCertificate();
        }
        writeLink(m_Host->url(), link == "other" ? certificate(newKeyPair(), 2) : link == "none" ? QSslCertificate() : m_Certificate);
        if (link == "missing") {
            QVERIFY(QFile::remove(m_Dir->filePath("app_link.json")));
        }

        int status = -1;
        HostLink app(m_Dir->path());
        app.request("POST", "/api/pin", { { "pin", "1234" } }, [&status](int code, const QJsonObject&) { status = code; });
        QTRY_COMPARE(status, 0);
        QVERIFY(m_Host->requests.isEmpty());
    }

    void certificateFromAnAuthorityIsPinnedToo()
    {
        m_Host->certificate = certificate(m_Keys, 3, "DNS:pc", newKeyPair());
        writeLink(m_Host->url(), m_Host->certificate);
        int status = -1;
        HostLink app(m_Dir->path());
        app.request("GET", "/api/pin", {}, [&status](int code, const QJsonObject&) { status = code; });
        QTRY_COMPARE(status, 200);

        writeLink(m_Host->url(), certificate(m_Keys, 4, "DNS:pc", newKeyPair()));
        status = -1;
        app.request("GET", "/api/pin", {}, [&status](int code, const QJsonObject&) { status = code; });
        QTRY_COMPARE(status, 0);
        QCOMPARE(m_Host->requests.size(), 1);
    }

    // The host asks for a login as a browser understands it
    void refusedKeyIsSentOnce()
    {
        m_System->knowsTheApp = false;
        int status = -1;
        HostLink app(m_Dir->path());
        app.request("GET", "/api/pin", {}, [&status](int code, const QJsonObject&) { status = code; });
        QTRY_COMPARE(status, 401);
        QCOMPARE(m_Host->requests.size(), 1);
    }

    void exitCodeOfTheHelperIsUnderstood_data()
    {
        QTest::addColumn<uint>("code");
        QTest::addColumn<int>("result");
        QTest::newRow("done") << 0u << int(Result::Done);
        QTest::newRow("failed") << 1u << int(Result::Failed);
        QTest::newRow("never set up") << 2u << int(Result::Failed);
        QTest::newRow("stock") << 3u << int(Result::StockInTheWay);
        QTest::newRow("not restored") << 4u << int(Result::NotRestored);
        QTest::newRow("settings not copied") << 5u << int(Result::NotCopied);
        QTest::newRow("crashed") << 0xC0000005u << int(Result::Failed);
    }

    void exitCodeOfTheHelperIsUnderstood()
    {
        QFETCH(uint, code);
        QTEST(int(HostControl::helperResult(code)), "result");
    }

    void keyStaysWithTheHostThatRedirects()
    {
        FakeHost other;
        other.onRequest = [](const FakeHost::Request&) { return FakeHost::answer("200 OK", {}); };
        m_Host->onRequest = [&other](const FakeHost::Request&) { return FakeHost::answer("307 Temporary Redirect", "Location: " + other.url().toEncoded() + "/\r\n"); };
        int status = -1;
        HostLink app(m_Dir->path());
        app.request("GET", "/api/pin", {}, [&status](int code, const QJsonObject&) { status = code; });
        QTRY_COMPARE(status, 307);
        QCOMPARE(other.connections, 0);
    }

    void folderThatIsUnknownIsNotTheCurrentOne()
    {
        const QString before = QDir::currentPath();
        QVERIFY(QDir::setCurrent(m_Dir->path()));
        const QUrl page = HostLink(QString()).webPage();
        QDir::setCurrent(before);
        QVERIFY(page.isEmpty());
        QCOMPARE(HostLink(m_Dir->path()).webPage(), m_Host->url());
    }

    void hashIsWrittenForTheUserAlone()
    {
        QVERIFY(!HostControl::writeKeyHash(QString(), "hash"));
        QVERIFY(HostControl::writeKeyHash(m_Dir->filePath("host"), "old one"));
        QVERIFY(HostControl::writeKeyHash(m_Dir->filePath("host"), "hash"));
        QFile file(m_Dir->filePath("host/credentials/app_key"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("hash"));
#ifndef Q_OS_WIN32
        const auto others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        QVERIFY(!(file.permissions() & others));
        QVERIFY(!(QFile::permissions(m_Dir->filePath("host/credentials")) & others));
#endif
    }

    void systemdSaysHowTheHostIs_data()
    {
        QTest::addColumn<QByteArray>("output");
        QTest::addColumn<bool>("enabled");
        QTest::addColumn<bool>("active");
        QTest::newRow("on") << QByteArray("ActiveState=active\nFragmentPath=/usr/lib/systemd/user/a.service\nUnitFileState=enabled\n") << true << true;
        QTest::newRow("off") << QByteArray("FragmentPath=/usr/lib/systemd/user/a.service\nUnitFileState=disabled\nActiveState=inactive\n") << false << false;
        QTest::newRow("failed") << QByteArray("FragmentPath=/usr/lib/systemd/user/a.service\nUnitFileState=enabled\nActiveState=failed\n") << true << false;
    }

    void systemdSaysHowTheHostIs()
    {
        QFETCH(QByteArray, output);
        const HostControl::Unit unit = HostControl::parseUnit(output);
        QCOMPARE(unit.path, "/usr/lib/systemd/user/a.service");
        QTEST(unit.enabled, "enabled");
        QTEST(unit.active, "active");
        QVERIFY(HostControl::parseUnit({}).path.isEmpty());
    }

    void hostIsLeftAloneUntilThePageOpens()
    {
        ThisComputer computer(m_Dir->path(), actions());
        QTRY_COMPARE(computer.state(), "on");
        QCOMPARE(m_Host->connections, 0);
        computer.watch(true);
        QTRY_COMPARE(computer.devices().size(), 1);
        QVERIFY(computer.allowed());
        QCOMPARE(computer.username(), "maria");
        QCOMPARE(computer.pairings().first().toMap()["name"].toString(), "Laptop");
        QCOMPARE(computer.devices().first().toMap()["name"].toString(), "Unnamed device");
    }

    void stateFollowsTheSystem_data()
    {
        QTest::addColumn<int>("state");
        QTest::addColumn<bool>("running");
        QTest::addColumn<QString>("shown");
        QTest::newRow("off") << int(State::Off) << false << "off";
        QTest::newRow("started by hand") << int(State::Off) << true << "on";
        QTest::newRow("needs approval") << int(State::NeedsApproval) << false << "needsApproval";
        QTest::newRow("on") << int(State::On) << true << "on";
    }

    void stateFollowsTheSystem()
    {
        QFETCH(int, state);
        QFETCH(bool, running);
        QFETCH(QString, shown);
        m_System->state = State(state);
        m_System->running = running;
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_COMPARE(computer.state(), shown);
    }

    void hostThatDoesNotAnswerIsSaid()
    {
        writeLink(m_Host->url(), certificate(newKeyPair(), 2));
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_COMPARE(computer.state(), "noAnswer");
        QVERIFY(!computer.allowed());
    }

    void hostHasTimeToStart()
    {
        m_System->state = State::Off;
        m_System->running = false;
        m_Answers["GET /api/remote-ultra/password"] = "503 Service Unavailable";
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_COMPARE(computer.state(), "off");
        computer.turnOn(false);
        QTRY_VERIFY(!m_Host->requests.isEmpty());
        QCOMPARE(computer.state(), "starting");
        m_Answers["GET /api/remote-ultra/password"] = "{\"status\":true,\"username\":\"\",\"streaming\":true}";
        QTRY_COMPARE(computer.state(), "on");
        QVERIFY(computer.streaming());
    }

    void hostThatNeverStartsIsSaid()
    {
        m_System->state = State::Off;
        m_System->running = false;
        m_Answers.clear();
        HostActions system = actions();
        system.startTimeoutMs = 0;
        ThisComputer computer(m_Dir->path(), system);
        computer.watch(true);
        QTRY_COMPARE(computer.state(), "off");
        computer.turnOn(false);
        QTRY_COMPARE(computer.state(), "noAnswer");
    }

    void hashIsWrittenOnceWhenTheHostDoesNotKnowTheApp()
    {
        m_System->knowsTheApp = false;
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_VERIFY(computer.allowed());
        QCOMPARE(m_System->allowed.load(), 1);
    }

    void administratorIsAskedOnlyWhenThePersonWants()
    {
        m_System->knowsTheApp = false;
        ThisComputer computer(m_Dir->path(), actions(true));
        computer.watch(true);
        QTRY_COMPARE(m_Host->requests.size(), 1);
        QVERIFY(!computer.allowed());
        QCOMPARE(m_System->allowed.load(), 0);

        // Nor is the key that was refused sent again
        computer.turnOff();
        QTRY_COMPARE(computer.state(), "off");
        m_System->state = State::On;
        QTRY_COMPARE(computer.state(), "on");
        computer.watch(false);
        computer.watch(true);
        QCOMPARE(m_Host->requests.size(), 1);

        computer.allow();
        QTRY_VERIFY(computer.allowed());
        QCOMPARE(m_System->allowed.load(), 1);
    }

    // The host does so after a while without a request
    void hostThatForgetsTheAppIsToldAgain()
    {
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_COMPARE(computer.devices().size(), 1);
        m_System->knowsTheApp = false;
        m_Answers["POST /api/clients/unpair"] = "{\"status\":true}";
        QSignalSpy failed(&computer, &ThisComputer::failed);
        computer.remove("d1");
        QTRY_VERIFY(!computer.busy());
        QCOMPARE(failed.count(), 0);
        QCOMPARE(m_System->allowed.load(), 1);
        QVERIFY(computer.allowed());
    }

    void administratorIsAskedAgainAfterTheHostForgotTheApp()
    {
        ThisComputer computer(m_Dir->path(), actions(true));
        computer.watch(true);
        QTRY_COMPARE(computer.devices().size(), 1);
        computer.watch(false);
        m_System->knowsTheApp = false;
        computer.watch(true);
        QTRY_VERIFY(!computer.allowed());
        QCOMPARE(computer.state(), "on");
        QVERIFY(computer.devices().isEmpty());
        computer.allow();
        QTRY_COMPARE(computer.devices().size(), 1);
    }

    void closedPageAsksNothing()
    {
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_COMPARE(computer.devices().size(), 1);
        computer.watch(false);
        computer.turnOff();
        QTRY_COMPARE(computer.state(), "off");
        const int before = m_Host->connections;
        m_System->state = State::On;
        computer.allow(); // looks at the state again when it is done
        QTRY_COMPARE(computer.state(), "on");
        QCOMPARE(m_Host->connections, before);
    }

    void stockInTheWayIsToldBeforeAnythingIsAsked()
    {
        m_System->state = State::Off;
        m_System->running = false;
        m_System->stock = true;
        ThisComputer computer(m_Dir->path(), actions());
        QSignalSpy found(&computer, &ThisComputer::stockFound);
        computer.turnOn(false);
        QTRY_COMPARE(found.count(), 1);
        QCOMPARE(m_System->turnedOn.load(), 0);
        computer.turnOn(true);
        QTRY_COMPARE(computer.state(), "starting");
        QTRY_VERIFY(m_System->replaced);
    }

    void onlyAFailureIsAnError_data()
    {
        QTest::addColumn<int>("result");
        QTest::addColumn<QStringList>("errors");
        QTest::newRow("failed") << int(Result::Failed) << QStringList("turnOn");
        QTest::newRow("not restored") << int(Result::NotRestored) << QStringList("notRestored");
        QTest::newRow("not copied") << int(Result::NotCopied) << QStringList("notCopied");
        QTest::newRow("cancelled") << int(Result::Cancelled) << QStringList();
    }

    void onlyAFailureIsAnError()
    {
        QFETCH(int, result);
        QFETCH(QStringList, errors);
        m_System->state = State::Off;
        m_System->running = false;
        m_System->result = Result(result);
        ThisComputer computer(m_Dir->path(), actions());
        QSignalSpy failed(&computer, &ThisComputer::failed);
        computer.turnOn(false);
        QVERIFY(computer.busy());
        QCOMPARE(computer.state(), "starting");
        QTRY_VERIFY(!computer.busy());
        QStringList reasons;
        for (const QList<QVariant>& arguments : failed) {
            reasons.append(arguments.first().toString());
        }
        QCOMPARE(reasons, errors);
        QTRY_COMPARE(computer.state(), "off");
    }

    void hostStartedByHandCanBeKeptOn()
    {
        m_System->state = State::Off;
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_VERIFY(computer.allowed());
        QCOMPARE(computer.state(), "on");
        QCOMPARE(computer.startsItself(), "no");
        computer.turnOn(false);
        QTRY_COMPARE(computer.startsItself(), "yes");
        QTRY_COMPARE(computer.state(), "on");
    }

    void turningOffForgetsTheDevices()
    {
        ThisComputer computer(m_Dir->path(), actions());
        computer.watch(true);
        QTRY_COMPARE(computer.devices().size(), 1);
        computer.turnOff();
        QTRY_COMPARE(computer.state(), "off");
        QVERIFY(computer.devices().isEmpty() && computer.pairings().isEmpty() && !computer.allowed());
    }

    void approvalSaysWhoAndForHowLong()
    {
        m_Answers["POST /api/pin"] = "{\"status\":true}";
        ThisComputer computer(m_Dir->path(), actions());
        QSignalSpy approved(&computer, &ThisComputer::approved);
        computer.approve("p1", "0429", "Laptop", "view", 7200);
        QTRY_COMPARE(approved.count(), 1);
        QVERIFY(approved.first().first().toBool());
        QCOMPARE(sent("POST /api/pin"), QJsonObject({ { "pairing_id", "p1" }, { "pin", "0429" }, { "name", "Laptop" }, { "access", "view" }, { "expires_in", 7200 } }));
    }

    void approvalIsRefusedDuringAStream()
    {
        m_Answers["POST /api/pin"] = "409 Conflict";
        ThisComputer computer(m_Dir->path(), actions());
        QSignalSpy approved(&computer, &ThisComputer::approved);
        computer.approve("p1", "0429", "Laptop", "full", 0);
        QTRY_COMPARE(approved.count(), 1);
        QVERIFY(!approved.first().first().toBool());
        QVERIFY(computer.streaming());
    }

    void passwordIsRefusedDuringAStream()
    {
        m_Answers["POST /api/remote-ultra/password"] = "409 Conflict";
        ThisComputer computer(m_Dir->path(), actions());
        QSignalSpy passwordSet(&computer, &ThisComputer::passwordSet);
        computer.setPassword("maria", "secret");
        QTRY_COMPARE(passwordSet.count(), 1);
        QVERIFY(!passwordSet.first().first().toBool());
        QVERIFY(computer.streaming());
    }

    void otherChangesReachTheHost()
    {
        m_Answers["DELETE /api/pin"] = m_Answers["POST /api/clients/unpair"] = m_Answers["POST /api/remote-ultra/password"] = "{\"status\":true}";
        ThisComputer computer(m_Dir->path(), actions());
        QSignalSpy failed(&computer, &ThisComputer::failed);
        QSignalSpy passwordSet(&computer, &ThisComputer::passwordSet);
        computer.refuse("p1");
        QTRY_VERIFY(!computer.busy());
        computer.remove("d1");
        QTRY_VERIFY(!computer.busy());
        computer.setPassword("maria", "secret");
        QTRY_COMPARE(passwordSet.count(), 1);
        QVERIFY(passwordSet.first().first().toBool());
        QCOMPARE(failed.count(), 0);
        QCOMPARE(sent("DELETE /api/pin"), QJsonObject({ { "pairing_id", "p1" } }));
        QCOMPARE(sent("POST /api/clients/unpair"), QJsonObject({ { "uuid", "d1" } }));
        QCOMPARE(sent("POST /api/remote-ultra/password"), QJsonObject({ { "username", "maria" }, { "password", "secret" } }));
    }
};

REGISTER_TEST(TestThisComputer)
#include "tst_thiscomputer.moc"
