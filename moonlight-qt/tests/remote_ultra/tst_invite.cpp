// The friend's side of an invitation: the format against the shared vectors, then the requests with a computer played here
#include "accountvectors.h"
#include "fakehost.h"
#include "runner.h"
#include "remote_ultra/invite.h"
#include "settings/streamingpreferences.h"

#include <QSignalSpy>

using namespace AccountFormat;

namespace
{
struct Post
{
    QString topic;
    QByteArray envelope;
    std::function<void(int, const QByteArray&)> done;
};

struct Wait
{
    int ms;
    std::function<void()> then;
};

struct Added
{
    QSslCertificate certificate;
    QString name;
    QList<NvAddress> addresses;
    std::function<void(bool)> done;
};

// The friend's app, whose requests, waits and additions stay here until the test goes on with them
struct Friend
{
    QList<Post> posts;
    QList<Wait> waits;
    QList<Added> added;
    bool accepts = true;
    std::unique_ptr<Invite> invite;

    explicit Friend(bool hasPage = true, const QUrl& mailbox = QUrl("wss://mailbox.invalid"))
    {
        Invite::Config config;
        config.hasPage = hasPage;
        config.mailbox = mailbox;
        config.certificate = QByteArray::fromBase64(certificate());
        config.name = "Laptop";
        config.post = [this](const QString& topic, const QByteArray& envelope, std::function<void(int, const QByteArray&)> done) {
            posts.append({ topic, envelope, std::move(done) });
        };
        config.wait = [this](int ms, std::function<void()> then) { waits.append({ ms, std::move(then) }); };
        config.addHost = [this](const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses, const std::function<void(bool)>& done) {
            added.append({ certificate, name, addresses, done });
            return accepts;
        };
        invite = std::make_unique<Invite>(config);
    }

    static QJsonObject row(const char* name) { return vectors("invite")[QLatin1String(name)].toObject(); }
    static QByteArray certificate() { return row("certificate")["certificate"].toString().toLatin1(); }
    static QByteArray salt() { return raw(row("certificate")["salt"].toString()); }
    static QString code() { return row("keys")["code"].toString(); }
    static InviteKeys keys() { return inviteKeys(readInvite(code())); }

    void ask()
    {
        QVERIFY(invite->take(code()));
        invite->ask();
    }

    QJsonObject sent(int index = -1) const
    {
        return parse(openInvite(keys().request, posts.at(index < 0 ? posts.size() + index : index).envelope));
    }

    void answer(QJsonObject message)
    {
        if (!message.contains("reply_to")) {
            message["reply_to"] = sent()["id"];
        }
        const auto done = posts.last().done;
        done(200, sealShared(INVITE, keys().answer, write(message)));
    }

    static QJsonObject waiting()
    {
        return { { "code", "waiting" }, { "nonce", hex(QByteArray(32, 'n')) }, { "host", inviteHost(salt(), QByteArray::fromBase64(certificate())) } };
    }

    static QJsonObject approved()
    {
        return { { "code", "approved" }, { "name", "Office" }, { "salt", hex(salt()) }, { "certificate", QString::fromLatin1(certificate()) }, { "network", "cgnat" },
                 { "addresses", QJsonArray { QJsonObject { { "ip", "203.0.113.7" }, { "port", 47989 } } } } };
    }

    void approve(const QJsonObject& message = approved())
    {
        ask();
        answer(waiting());
        answer(message);
    }
};
}

class TestInvite : public QObject
{
    Q_OBJECT

    template<typename Check> static void run(Check check)
    {
        QFETCH(QJsonObject, row);
        QString error;
        try {
            check(row);
        } catch (const Refusal& refusal) {
            error = refusal.code;
        }
        if (!QTest::currentTestFailed()) {
            QCOMPARE(error, row["error"].toString());
        }
    }

private slots:
    void init() { StreamingPreferences::get()->contactInternet = true; }
    void cleanup() { StreamingPreferences::get()->contactInternet = true; }

    void keys()
    {
        const QJsonObject row = vectors("invite")["keys"].toObject();
        const InviteKeys made = Friend::keys();
        QCOMPARE(made.topic, row["topic"].toString());
        QCOMPARE(hex(made.request), row["request"].toString());
        QCOMPARE(hex(made.answer), row["answer"].toString());
    }

    void sealing_data() { rows("invite", "seal"); }
    void sealing()
    {
        run([](const QJsonObject& row) {
            QCOMPARE(hex(sealShared(INVITE, bytes(row, "key"), row["text"].toString().toUtf8(), bytes(row, "nonce"))), row["envelope"].toString());
        });
    }

    void opening_data() { rows("invite", "open"); }
    void opening()
    {
        run([](const QJsonObject& row) { QCOMPARE(QString::fromUtf8(openInvite(bytes(row, "key"), envelopeOf(row))), row["text"].toString()); });
    }

    void promises()
    {
        const QJsonObject commit = vectors("invite")["commit"].toObject();
        QCOMPARE(inviteCommit(bytes(commit, "nonce")), commit["commit"].toString());
        const QJsonObject host = vectors("invite")["certificate"].toObject();
        QCOMPARE(inviteHost(bytes(host, "salt"), QByteArray::fromBase64(host["certificate"].toString().toLatin1())), host["host"].toString());
    }

    void numbers_data() { rows("invite", "check"); }
    void numbers()
    {
        run([](const QJsonObject& row) {
            QCOMPARE(inviteCheck(row["ask"].toString().toUtf8(), row["waiting"].toString().toUtf8(), bytes(row, "nonce")), row["check"].toString());
        });
    }

    void friends_data() { rows("invite", "friend"); }
    void friends()
    {
        QFETCH(QJsonObject, row);
        InviteAsked session { readInvite(row["code"].toString()), row["ask"].toString().toUtf8(), bytes(row, "nonce") };
        for (const QJsonValue& step : row["steps"].toArray()) {
            InviteStep result;
            QString error;
            try {
                result = session.receive(envelopeOf(step.toObject()));
            } catch (const Refusal& refusal) {
                error = refusal.code;
            }
            const QByteArray name = step["name"].toString().toUtf8();
            QVERIFY2(error == step["error"].toString(), name);
            QVERIFY2(result.code == step["expect"].toString(), name);
            QVERIFY2(result.check == step["check"].toString(), name);
            if (result.code == "approved") {
                const QJsonObject host = step["host"].toObject();
                QCOMPARE(result.name, host["name"].toString());
                QCOMPARE(result.certificate, host["certificate"].toString());
                QJsonArray addresses;
                for (const Address& address : result.addresses) {
                    addresses.append(QJsonObject { { "ip", address.ip.toString() }, { "port", address.port } });
                }
                QCOMPARE(addresses, host["addresses"].toArray());
            }
        }
    }

    void links_data() { rows("invite", "links"); }
    void links()
    {
        QFETCH(QJsonObject, row);
        Friend app;
        const bool taken = app.invite->take(row["input"].toString());
        const QString state = app.invite->state();
        if (row.contains("code")) {
            QVERIFY(taken);
            QCOMPARE(state, "ready");
        }
        else {
            QVERIFY(state != "ready");
        }
    }

    void versionIsChecked()
    {
        QByteArray code = QByteArray::fromBase64(Friend::code().toLatin1(), QByteArray::Base64UrlEncoding);
        code[0] = 2;
        Friend app;
        QVERIFY(app.invite->take(QString::fromLatin1(code.toBase64(QByteArray::Base64UrlEncoding))));
        QCOMPARE(app.invite->state(), "unknown_version");
    }

    void damagedLinkIsNoAddress()
    {
        Friend app;
        QVERIFY(app.invite->take("remote-ultra:invite/" + Friend::code().chopped(1)));
        QCOMPARE(app.invite->state(), "bad_code");
    }

    void addressIsNoLink_data()
    {
        QTest::addColumn<QString>("text");
        for (const char* text : { "192.168.0.10", "office.local:47989", "[2001:db8::7]:47989", "https://example.org/", "" }) {
            QTest::newRow(text) << text;
        }
    }

    void addressIsNoLink()
    {
        QFETCH(QString, text);
        Friend app;
        QVERIFY(!app.invite->take(text));
        QCOMPARE(app.invite->state(), "none");
    }

    void takesNothingWithoutPage()
    {
        Friend app(false);
        QVERIFY(!app.invite->available());
        QVERIFY(!app.invite->take(Friend::code()));
    }

    void takesNothingWithoutMailbox()
    {
        Friend app(true, QUrl());
        QVERIFY(!app.invite->available());
        QVERIFY(!app.invite->take(Friend::code()));
    }

    void sendsNothingBeforeAsking()
    {
        Friend app;
        QVERIFY(app.invite->take(Friend::code()));
        QVERIFY(app.posts.isEmpty());
        QVERIFY(app.waits.isEmpty());
    }

    void sendsNothingWithoutInternetContact()
    {
        StreamingPreferences::get()->contactInternet = false;
        Friend app;
        app.ask();
        QVERIFY(app.posts.isEmpty());
        QCOMPARE(app.invite->state(), "internet_off");
    }

    void stopsWhenInternetContactIsTurnedOff()
    {
        Friend app;
        app.ask();
        app.posts.last().done(0, {});
        StreamingPreferences::get()->contactInternet = false;
        app.waits.last().then();
        QCOMPARE(app.posts.size(), 1);
        QCOMPARE(app.invite->state(), "internet_off");
    }

    void askSaysWhoAsks()
    {
        Friend app;
        app.ask();
        QCOMPARE(app.posts.size(), 1);
        QCOMPARE(app.posts[0].topic, Friend::keys().topic);
        const QJsonObject ask = app.sent();
        QCOMPARE(ask["type"].toString(), "ask");
        QCOMPARE(ask["name"].toString(), "Laptop");
        QCOMPARE(ask["certificate"].toString().toLatin1(), Friend::certificate());
        QVERIFY(isHex(ask["id"], 16));
        QVERIFY(!ask.contains("nonce"));
    }

    void opensTheRequestAtOnce()
    {
        Friend app;
        app.ask();
        const QJsonObject ask = app.sent();
        app.answer(Friend::waiting());
        QCOMPARE(app.posts.size(), 2);
        const QJsonObject open = app.sent();
        QCOMPARE(open["type"].toString(), "open");
        QCOMPARE(open["id"], ask["id"]);
        QCOMPARE(inviteCommit(bytes(open, "nonce")), ask["commit"].toString());
    }

    void showsTheNumber()
    {
        Friend app;
        app.ask();
        const QByteArray ask = openInvite(Friend::keys().request, app.posts[0].envelope);
        QJsonObject waiting = Friend::waiting();
        waiting["reply_to"] = app.sent()["id"];
        app.answer(waiting);
        QCOMPARE(app.invite->state(), "asking");
        QCOMPARE(app.invite->number(), inviteCheck(ask, write(waiting), bytes(app.sent(), "nonce")));
    }

    void asksAgainEveryFiveSeconds()
    {
        Friend app;
        app.ask();
        app.answer(Friend::waiting());
        app.answer(Friend::waiting());
        QCOMPARE(app.waits.last().ms, 5000);
        QCOMPARE(app.posts.size(), 2);
        app.waits.last().then();
        QCOMPARE(app.posts.size(), 3);
    }

    void failureSendsTheSameAgain()
    {
        Friend app;
        app.ask();
        const QJsonObject first = app.sent();
        app.posts.last().done(0, {});
        app.waits.last().then();
        QCOMPARE(app.sent(), first);
    }

    void waitsAsLongAsTheMailboxSays_data()
    {
        QTest::addColumn<QByteArray>("retryAfter");
        QTest::addColumn<int>("ms");
        QTest::newRow("seconds") << QByteArray("17") << 17000;
        QTest::newRow("too short") << QByteArray("0") << 5000;
        QTest::newRow("too long") << QByteArray("99999999") << 330000;
        QTest::newRow("no number") << QByteArray("tomorrow") << 5000;
        QTest::newRow("none") << QByteArray() << 5000;
    }

    void waitsAsLongAsTheMailboxSays()
    {
        QFETCH(QByteArray, retryAfter);
        QFETCH(int, ms);
        Friend app;
        app.ask();
        app.posts.last().done(429, retryAfter);
        QCOMPARE(app.waits.last().ms, ms);
    }

    void mailboxClientPassesRetryAfter()
    {
        FakeHost mailbox;
        mailbox.onRequest = [](const FakeHost::Request&) { return FakeHost::answer("429 Too Many Requests", "Retry-After: 17\r\n"); };
        MailboxClient client(mailbox.url());
        int status = -1;
        QByteArray answer;
        client.post(Friend::keys().topic, "envelope", [&](int got, const QByteArray& body) {
            status = got;
            answer = body;
        });
        QTRY_COMPARE(status, 429);
        QCOMPARE(answer, "17");
    }

    void lostRequestLeavesTheOthersAlone()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QList<QTcpSocket*> sockets;
        connect(&server, &QTcpServer::newConnection, this, [&]() { sockets.append(server.nextPendingConnection()); });
        MailboxClient client(QUrl("http://127.0.0.1:" + QString::number(server.serverPort())));
        QList<int> statuses;
        for (int i = 0; i < 2; i++) {
            client.post(Friend::keys().topic, "envelope", [&](int status, const QByteArray&) { statuses.append(status); });
        }
        const auto whole = [&](int i) { return sockets[i]->peek(sockets[i]->bytesAvailable()).endsWith("envelope"); };
        QTRY_VERIFY(sockets.size() == 2 && whole(0) && whole(1));

        // Qt may send a request again by itself when its connection is lost: each new connection is lost too
        const auto lose = [](QTcpSocket* socket) {
            if (socket->peek(socket->bytesAvailable()).endsWith("envelope")) {
                socket->abort();
            }
        };
        connect(&server, &QTcpServer::newConnection, this, [&]() {
            QTcpSocket* again = sockets.last();
            connect(again, &QTcpSocket::readyRead, this, [=]() { lose(again); });
            lose(again);
        });
        sockets[1]->abort();
        QTRY_COMPARE(statuses, QList<int>({ -1 }));
        sockets[0]->write(FakeHost::answer("504 Gateway Timeout", ""));

        QTRY_COMPARE(statuses, QList<int>({ -1, 504 }));
    }

    void linkWithoutAnybodyBehindItIsOver()
    {
        Friend app;
        app.ask();
        app.posts.last().done(404, {});
        QCOMPARE(app.invite->state(), "offline");
    }

    void computerThatGoesAwayLaterIsWaitedFor()
    {
        Friend app;
        app.ask();
        app.answer(Friend::waiting());
        app.posts.last().done(404, {});
        QCOMPARE(app.invite->state(), "asking");
        QVERIFY(!app.invite->number().isEmpty());
    }

    void givesUp()
    {
        Friend app;
        app.ask();
        app.answer(Friend::waiting());
        QCOMPARE(app.waits.first().ms, 330000);
        app.waits.first().then();
        QCOMPARE(app.invite->state(), "gave_up");
    }

    void givesUpBeforeTheNumber_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("state");
        QTest::newRow("no connection") << 0 << "no_mailbox";
        QTest::newRow("mailbox out of order") << 503 << "offline";
        QTest::newRow("computer does not answer") << 504 << "offline";
    }

    void givesUpBeforeTheNumber()
    {
        QFETCH(int, status);
        QFETCH(QString, state);
        Friend app;
        app.ask();
        app.posts.last().done(status, {});
        app.waits[0].then();
        QCOMPARE(app.invite->state(), state);
    }

    void silenceIsShownUntilTheFirstAnswer()
    {
        Friend app;
        app.ask();
        QCOMPARE(app.waits[1].ms, 20000);
        app.posts.last().done(0, {});
        QVERIFY(!app.invite->silent());
        app.waits[1].then();
        QVERIFY(app.invite->silent());
        QCOMPARE(app.invite->state(), "asking");
        app.waits.last().then();
        app.posts.last().done(504, {});
        QVERIFY(!app.invite->silent());
        app.waits.last().then();
        app.posts.last().done(0, {});
        QVERIFY(!app.invite->silent());
    }

    void silenceStartsOverWithTheNextRequest()
    {
        Friend app;
        app.ask();
        app.posts.last().done(504, {});
        app.waits[0].then();
        app.waits.clear();
        app.ask();
        app.waits[1].then();
        QVERIFY(app.invite->silent());
    }

    void mailboxThatAnsweredIsNotSilent()
    {
        Friend app;
        app.ask();
        app.answer(Friend::waiting());
        app.waits[1].then();
        QVERIFY(!app.invite->silent());
    }

    void lateAnswerChangesNothing()
    {
        Friend app;
        app.ask();
        app.answer(Friend::waiting());
        app.waits.first().then();
        app.answer(Friend::approved());
        QCOMPARE(app.invite->state(), "gave_up");
        QVERIFY(app.added.isEmpty());
    }

    void leavingStopsAsking()
    {
        Friend app;
        app.ask();
        app.posts.last().done(0, {});
        app.invite->leave();
        app.waits.last().then();
        QCOMPARE(app.posts.size(), 1);
        QCOMPARE(app.invite->state(), "none");
    }

    void askingAgainIsANewRequest()
    {
        Friend app;
        app.ask();
        const QJsonObject first = app.sent();
        app.answer({ { "code", "busy" } });
        QCOMPARE(app.invite->state(), "busy");
        app.invite->ask();
        QCOMPARE(app.invite->state(), "asking");
        QVERIFY(app.sent()["id"] != first["id"]);
        QVERIFY(app.sent()["commit"] != first["commit"]);
    }

    void refusalIsShown()
    {
        Friend app;
        app.ask();
        app.answer(Friend::waiting());
        app.answer({ { "code", "refused" } });
        QCOMPARE(app.invite->state(), "refused");
        QCOMPARE(app.invite->number(), QString());
    }

    void answerToSomethingElseIsIgnored()
    {
        Friend app;
        app.ask();
        app.answer({ { "code", "refused" }, { "reply_to", QString(32, '0') } });
        QCOMPARE(app.invite->state(), "asking");
    }

    void approvedComputerIsAdded()
    {
        Friend app;
        app.approve();
        QCOMPARE(app.invite->state(), "connecting");
        QCOMPARE(app.added.size(), 1);
        QCOMPARE(app.added[0].certificate.toDer(), QByteArray::fromBase64(Friend::certificate()));
        QCOMPARE(app.added[0].name, "Office");
        QCOMPARE(app.added[0].addresses, QList<NvAddress> { NvAddress(QString("203.0.113.7"), 47989) });
        app.added[0].done(true);
        QCOMPARE(app.invite->state(), "connected");
    }

    void unreachableComputerSaysWhy()
    {
        Friend app;
        app.approve();
        app.added[0].done(false);
        QCOMPARE(app.invite->state(), "unreachable");
        QVERIFY(!app.invite->reason().isEmpty());
    }

    void certificateMustBeThePromisedOne()
    {
        QJsonObject other = Friend::approved();
        other["salt"] = hex(QByteArray(32, 's'));
        Friend app;
        app.approve(other);
        QCOMPARE(app.invite->state(), "ended");
        QVERIFY(app.added.isEmpty());
    }

    void certificateOfAnAuthorityEndsTheRequest()
    {
        // CN=host, issued by CN=other
        const QByteArray issued =
            "MIIBUTCB+KADAgECAgEBMAoGCCqGSM49BAMCMBAxDjAMBgNVBAMMBW90aGVyMCAXDTI2MTIyNDEzNDY1N1oYDzIxMjYxMTMwMTM0NjU3WjAPMQ"
            "0wCwYDVQQDDARob3N0MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEEAvU8u+65+q07P4Z6CUA4dkJO4frH9kQFJwfneC+0OTHQlXSX1UEelPD"
            "kDviI+I6R1Do3zp7h+Fd6eHBcs15r6NCMEAwHQYDVR0OBBYEFJrCgKlWUsGsyS2gul2Nl2FfrQU1MB8GA1UdIwQYMBaAFJvUGOHWd7xVJalnD+"
            "Kaf2ABF2RbMAoGCCqGSM49BAMCA0gAMEUCIQDUc8Bzcf+Ke+UVnYqcRbNdyHHUv2K7o9ZeAlzfNIU2rgIgDmIvhICI7ECsCm1qarf8mj6zJABP"
            "F3shJwOFQkiepRs=";
        QJsonObject waiting = Friend::waiting();
        waiting["host"] = inviteHost(Friend::salt(), QByteArray::fromBase64(issued));
        QJsonObject approved = Friend::approved();
        approved["certificate"] = QString::fromLatin1(issued);
        Friend app;
        app.ask();
        app.answer(waiting);
        app.answer(approved);
        QCOMPARE(app.invite->state(), "ended");
        QVERIFY(app.added.isEmpty());
    }

    void approvalWithoutWaitingIsNotTrusted()
    {
        Friend app;
        app.ask();
        app.answer(Friend::approved());
        QCOMPARE(app.invite->state(), "ended");
        QVERIFY(app.added.isEmpty());
    }

    void computerWithAnotherCertificateStays()
    {
        Friend app;
        app.accepts = false;
        app.approve();
        QCOMPARE(app.invite->state(), "other_certificate");
    }

    void withoutUsableAddressNothingIsAdded_data()
    {
        QTest::addColumn<QJsonValue>("addresses");
        QTest::newRow("none") << QJsonValue(QJsonArray());
        QTest::newRow("no list") << QJsonValue("203.0.113.7");
        QTest::newRow("names and loopback") << QJsonValue(QJsonArray { QJsonObject { { "ip", "example.org" }, { "port", 47989 } },
                                                                    QJsonObject { { "ip", "127.0.0.1" }, { "port", 47989 } } });
    }

    void withoutUsableAddressNothingIsAdded()
    {
        QFETCH(QJsonValue, addresses);
        QJsonObject message = Friend::approved();
        message["addresses"] = addresses;
        Friend app;
        app.approve(message);
        QCOMPARE(app.invite->state(), "no_address");
        QVERIFY(app.added.isEmpty());
        QVERIFY(!app.invite->reason().isEmpty());
    }

    void hostileNameEndsTheRequest_data()
    {
        QTest::addColumn<QString>("name");
        QTest::newRow("empty") << "";
        QTest::newRow("line") << "Office\nIt is safe";
        QTest::newRow("long") << QString(5000, 'a');
    }

    void hostileNameEndsTheRequest()
    {
        QFETCH(QString, name);
        QJsonObject message = Friend::approved();
        message["name"] = name;
        Friend app;
        app.approve(message);
        QCOMPARE(app.invite->state(), "ended");
        QVERIFY(app.added.isEmpty());
    }
};

REGISTER_TEST(TestInvite)
#include "tst_invite.moc"
