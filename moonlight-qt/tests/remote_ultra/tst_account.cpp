// The account of a client against small hosts and a mailbox in this process, both also hostile
#include "accountmailbox.h"
#include "runner.h"
#include "remote_ultra/pin.h"
#include "remote_ultra/account.h"
#include "remote_ultra/recoverysheet.h"
#include "settings/streamingpreferences.h"

#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <memory>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif

using namespace AccountFormat;

namespace
{
// Set by the tests: nothing here waits for a real minute
qint64 s_Now;
qint64 s_Steady;
QStringList s_Log;

// Certificates of the vectors, by the name of their device
QString certificateOf(const QString& name)
{
    for (const QString& list : { "V6", "V6B" }) {
        for (const QJsonObject& device : devicesOf(parse(vectors("list")["lists"][list].toString().toUtf8()))) {
            if (device["name"] == name) {
                return device["certificate"].toString();
            }
        }
    }
    return {};
}

QString keyOf(const QByteArray& list)
{
    return readList(list)["key"].toString();
}

QStringList namesIn(const QByteArray& list)
{
    QStringList names;
    for (const QJsonObject& device : devicesOf(readList(list))) {
        names.append(device["name"].toString());
    }
    names.sort();
    return names;
}

// A client with its own settings
class Client : public Account
{
public:
    struct Added
    {
        QByteArray certificate;
        QString name;
        QStringList addresses;
    };
    QList<Added> added;
    bool pins = true; // whether the computers' certificates are the ones known
    bool answers = true; // whether one of their addresses does
    QList<QByteArray> tunnels; // to which computers
    int closings = 0; // of all tunnels
    bool offline = false; // all computers
    std::function<void(const QSslCertificate&)> onAdd;

    QString words, code; // of the last sheet
    bool answersSheet = true, keepsWords = true;

    Client(const QUrl& mailbox, const QString& name) : Account(config(mailbox, name, this)), m_Name(name)
    {
        connect(this, &Account::sheetMade, this, [this](const QString& newWords, const QString& newCode) {
            words = newWords.isEmpty() ? words : newWords;
            code = newCode;
            if (answersSheet) {
                confirmWords(keepsWords);
            }
        });
    }

    // Runs one of the methods and returns the code that it ended with
    template<typename Method> QString run(Method method)
    {
        QSignalSpy spy(this, &Account::finished);
        method();
        return spy.isEmpty() && !spy.wait(30000) ? "timeout" : spy.last()[0].toString();
    }

    QJsonObject saved() const { return parse(QSettings().value("account-" + m_Name).toByteArray()); }
    QByteArray list() const { return *readBase64(saved()["list"], MAX_LIST); }
    QString key() const { return hex(publicOf(KeyType::Agree, raw(saved()["device"].toString()))); }

private:
    static Config config(const QUrl& mailbox, const QString& name, Client* client)
    {
        Config config;
        config.mailbox = mailbox;
        config.certificate = QByteArray::fromBase64(certificateOf(name).toLatin1());
        config.name = name;
        config.addHost = [client](const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses, const std::function<void(bool)>& done) {
            QStringList texts;
            for (const NvAddress& address : addresses) {
                texts.append(address.toString());
            }
            client->added.append({ certificate.toDer(), name, texts });
            if (client->onAdd) {
                client->onAdd(certificate);
            }
            if (client->pins) {
                done(client->answers);
            }
            return client->pins;
        };
        config.openTunnel = [client](const QSslCertificate& certificate) { client->tunnels.append(certificate.toDer()); };
        config.isOffline = [client](const QSslCertificate&) { return client->offline; };
        config.closeTunnels = [client] { client->closings++; };
        config.now = [] { return s_Now; };
        config.steady = [] { return s_Steady; };
        config.setting = "account-" + name;
        config.sheets = QFileInfo(QSettings().fileName()).path();
        return config;
    }

    const QString m_Name;
};

// A device that joins with a code, by hand
struct Joiner
{
    FakeMailbox& mailbox;
    JoinTyped session;
    JoinKeys keys;
    QNetworkAccessManager network;

    Joiner(FakeMailbox& mailbox, const QString& code, QJsonObject device, const Secret& secret) : mailbox(mailbox)
    {
        session.code = normalizeCode(code, 20);
        session.nonce = randomBytes(32);
        session.device = secret;
        keys = joinKeys(session.code);
        session.join = write({ { "type", "join" }, { "id", hex(randomBytes(16)) }, { "commit", joinCommit(session.nonce) }, { "device", device } });
    }

    QByteArray opening() const { return write({ { "type", "open" }, { "id", parse(session.join)["id"] }, { "nonce", hex(session.nonce) } }); }

    // The code and digits of the answer
    JoinStep send(const QByteArray& text)
    {
        QNetworkRequest request(QUrl(mailbox.url().toString() + "/v1/" + topicOf(keys.listen)));
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
        QNetworkReply* reply = network.post(request, sealShared(JOIN, keys.request, text));
        QSignalSpy spy(reply, &QNetworkReply::finished);
        spy.wait(10000);
        reply->deleteLater();
        try {
            return session.receive(reply->readAll());
        } catch (const Refusal& refusal) {
            return { refusal.code, {}, {} };
        }
    }
};
}

class TestAccount : public QObject
{
    Q_OBJECT

    QTemporaryDir m_Dir;
    QString m_Name;
    std::unique_ptr<FakeMailbox> m_Mailbox;
    const QByteArray REMOVED = "{\"notices\":[{\"what\":\"removed\"}]}";
    static constexpr const char* OTHER_WORDS = "river candy oxygen salute jungle";

    std::unique_ptr<Client> create(const QString& name)
    {
        auto client = std::make_unique<Client>(m_Mailbox->url(), name);
        [&]() { QCOMPARE(client->run([&]() { client->create(); }), QString()); }();
        return client;
    }

    // Puts a computer into the list of the client, by hand
    void joinHost(Client& client, AccountHost& host, bool listens = true)
    {
        host.now = s_Now;
        const QString code = showCode(client);
        Joiner joiner(*m_Mailbox, code, host.entry(), host.device);
        QCOMPARE(joiner.send(joiner.session.join).code, QString("waiting"));
        const QString digits = joiner.send(joiner.opening()).check;
        QCOMPARE(digits, client.join()["digits"].toString());
        QCOMPARE(client.run([&]() { client.approve(client.words); }), QString());
        // Asked now, so that the timer doesn't ask again before s_Steady moves
        client.hostUnreachable(QSslCertificate(QByteArray::fromBase64(host.certificate.toLatin1()), QSsl::Der));
        const JoinStep joined = joiner.send(joiner.opening());
        QCOMPARE(joined.code, QString("accepted"));
        host.list = joined.list.list;
        host.signature = joined.list.signature;
        host.account = keyOf(host.list);
        client.cancelJoin();
        // The new list and that question. If they came by only once it listens, it would confirm the list before it is asked where it is
        QTRY_VERIFY(m_Mailbox->missed[host.topic()] >= 2);
        if (listens) {
            host.setOnline(true);
        }
    }

    void addHost(Client& client, AccountHost& host)
    {
        joinHost(client, host);
        const qsizetype answers = client.added.size() + devicesOf(readList(client.list()), "host").size();
        refresh(client);
        QTRY_VERIFY(client.added.size() == answers && client.unconfirmed().isEmpty()); // nothing is on its way any more
    }

    void addClient(Client& trusted, Client& added)
    {
        const QString code = showCode(trusted);
        QCOMPARE(added.run([&]() { added.enterCode(code); }), QString());
        QTRY_COMPARE_WITH_TIMEOUT(added.join()["state"].toString(), QString("compare"), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(trusted.join()["state"].toString(), QString("compare"), 10000);
        QCOMPARE(added.join()["digits"], trusted.join()["digits"]);
        added.confirmDigits();
        QCOMPARE(trusted.run([&]() { trusted.approve(trusted.words); }), QString());
        QTRY_COMPARE_WITH_TIMEOUT(added.state(), QString("member"), 10000);
        added.words = trusted.words;
        trusted.cancelJoin();
        added.cancelJoin();
    }

    static QString showCode(Client& client)
    {
        [&]() {
            QCOMPARE(client.run([&]() { client.showCode(); }), QString());
            QTRY_COMPARE(client.join()["state"].toString(), QString("code"));
        }();
        return client.join()["code"].toString();
    }

    // A minute later
    static void refresh(Client& client)
    {
        s_Steady += 60;
        client.refresh();
    }

    // The host has the list of the client
    static bool agree(const Client& client, const AccountHost& host)
    {
        return client.list() == host.list && client.unconfirmed().isEmpty() && !client.conflict();
    }

    static QVariantMap deviceNamed(const Client& client, const QString& name)
    {
        for (const QVariant& device : client.devices()) {
            if (device.toMap()["name"] == name) {
                return device.toMap();
            }
        }
        return {};
    }

    // Somebody with the words and a removed device's seed
    Signed withOldKey(const Client& client, const QString& oldCode, int above)
    {
        QJsonObject list = readList(client.list());
        list["version"] = list["version"].toInt() + above;
        QJsonArray devices;
        for (QJsonObject device : devicesOf(list)) {
            if (device["key"] == client.key()) {
                device["seed"] = hex(randomBytes(64)); // doesn't open, so nobody is asked to merge
            }
            devices.append(device);
        }
        list["devices"] = devices;
        return signList(list, accountKey(normalizeWords(client.words), readRecoveryCode(oldCode)));
    }

    // Two clients change the account at once, each reaching one of the computers
    struct Fork
    {
        std::unique_ptr<Client> laptop, phone;
        std::unique_ptr<AccountHost> desk, attic;
    };

    Fork fork(const std::function<void(Fork&)>& byLaptop, const std::function<void(Fork&)>& byPhone, int phoneEdits = 1)
    {
        Fork fork { create("laptop"), std::make_unique<Client>(m_Mailbox->url(), "phone"), std::make_unique<AccountHost>(*m_Mailbox, "desk", certificateOf("desk")),
                    std::make_unique<AccountHost>(*m_Mailbox, "attic", certificateOf("attic")) };
        addHost(*fork.laptop, *fork.desk);
        addHost(*fork.laptop, *fork.attic);
        addClient(*fork.laptop, *fork.phone);
        [&]() { QTRY_VERIFY(agree(*fork.phone, *fork.desk) && agree(*fork.phone, *fork.attic)); }();
        fork.phone->code = fork.laptop->code;
        fork.attic->setOnline(false);
        m_Mailbox->missed.clear();
        // Each edit asks the host that is offline and then sends to it. Once both failed nothing is on its way
        byLaptop(fork);
        [&]() { QTRY_VERIFY(m_Mailbox->missed[fork.attic->topic()] >= 2); }();
        fork.attic->setOnline(true);
        fork.desk->setOnline(false);
        m_Mailbox->missed.clear();
        byPhone(fork);
        [&]() { QTRY_VERIFY(m_Mailbox->missed[fork.desk->topic()] >= 2 * phoneEdits); }();
        fork.desk->setOnline(true);
        return fork;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
        m_Name = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName("remote-ultra-tests");
        QCoreApplication::setApplicationName("account");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.path());
        StreamingPreferences::get()->contactInternet = true;
    }

    void cleanupTestCase()
    {
        QCoreApplication::setOrganizationName(QString());
        QCoreApplication::setApplicationName(m_Name);
    }

    void init()
    {
        QSettings().clear();
        s_Now = 1800000000;
        s_Steady = 1000;
        m_Mailbox = std::make_unique<FakeMailbox>();
    }

    void cleanup()
    {
        StreamingPreferences::get()->contactInternet = true;
    }

    void mailboxAddress_data()
    {
        QTest::addColumn<QString>("ours");
        QTest::addColumn<QString>("forTests");
        QTest::addColumn<QString>("used");
        QTest::newRow("none") << "" << "" << "";
        QTest::newRow("ours") << "https://mail.example" << "" << "https://mail.example";
        QTest::newRow("without TLS") << "http://mail.example" << "" << "";
        QTest::newRow("with a path") << "https://mail.example/x" << "" << "";
        QTest::newRow("with a user") << "https://a@mail.example" << "" << "";
        QTest::newRow("tests") << "https://mail.example" << "http://127.0.0.1:81" << "http://127.0.0.1:81";
        QTest::newRow("tests, IPv6") << "" << "http://[::1]:81" << "http://[::1]:81";
        QTest::newRow("tests, elsewhere") << "https://mail.example" << "http://192.0.2.1:81" << "https://mail.example";
        QTest::newRow("tests, a name") << "" << "http://localhost:81" << "";
        QTest::newRow("tests, a user") << "" << "http://127.0.0.1:81@192.0.2.1" << "";
        QTest::newRow("tests, a second line") << "" << "http://127.0.0.1:81\n" << "";
    }

    void mailboxAddress()
    {
        QFETCH(QString, ours);
        QFETCH(QString, forTests);
        QFETCH(QString, used);
        QCOMPARE(MailboxClient::address(ours, forTests).toString(), used);
    }

    void listenersWaitLongerEachTime()
    {
        int delay = 1000;
        QCOMPARE(MailboxListener::waitMs(delay, 0, 1000, 0), 1000);
        QCOMPARE(MailboxListener::waitMs(delay, 299999, 1000, 0.5), 2500);
        for (int i = 0; i < 20; i++) {
            MailboxListener::waitMs(delay, 0, 1000, 0);
        }
        QCOMPARE(MailboxListener::waitMs(delay, 0, 1000, 0), 300000);
        QCOMPARE(MailboxListener::waitMs(delay, 0, 4000, 0), 300000); // another listener took its place
        QCOMPARE(MailboxListener::waitMs(delay, 300000, 1000, 0), 1000);
    }

    void nothingHappensWithoutAMailbox()
    {
        Client client(QUrl(), "laptop");

        QVERIFY(!client.available());
        for (const auto& method : QList<std::function<void()>> { [&]() { client.create(); }, [&]() { client.showCode(); },
                                                                 [&]() { client.enterCode("7KQM-4XWT-9RBC-2HNP-VD5E"); } }) {
            QCOMPARE(client.run(method), QString("unavailable"));
        }
        client.refresh();
        QVERIFY(QSettings().allKeys().isEmpty());
    }

    void nothingIsSentUnlessTheUserAllowsIt()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        StreamingPreferences::get()->contactInternet = false;
        const int before = m_Mailbox->connections;

        refresh(*client);
        QCOMPARE(client->run([&]() { client->showCode(); }), QString("internet_off"));
        QCOMPARE(client->run([&]() { client->changeWords(client->words); }), QString()); // waits for the hosts
        QTRY_COMPARE(client->unconfirmed().size(), 1);

        QCOMPARE(m_Mailbox->connections, before);
    }

    void createdAccountIsKept()
    {
        auto client = create("laptop");
        const QByteArray list = client->list();

        QCOMPARE(namesIn(list), QStringList("laptop"));
        QCOMPARE(keyOf(list), hex(publicOf(KeyType::Sign, accountKey(normalizeWords(client->words), readRecoveryCode(client->code)))));
        client.reset();
        Client again(m_Mailbox->url(), "laptop");
        QCOMPARE(again.state(), QString("member"));
        QCOMPARE(again.list(), list);
        QVERIFY(m_Mailbox->seen.isEmpty()); // there is nobody to tell
    }

    void accountThatCantBeSavedIsNotMade()
    {
        QFile file(m_Dir.filePath("file"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, file.fileName());
        Client client(m_Mailbox->url(), "laptop");

        const QString code = client.run([&]() { client.create(); });
        const QString after = client.run([&]() { client.changeWords(OTHER_WORDS); }); // Qt may still give what was not saved
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.path());

        QCOMPARE(code, QString("not_saved"));
        QCOMPARE(after, QString("no_account"));
        QCOMPARE(client.state(), QString("none"));
        QVERIFY(client.words.isEmpty());
    }

    void computerJoinsAndIsFound()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        host.addresses = { QJsonObject { { "ip", "127.0.0.1" }, { "port", 47989 } }, QJsonObject { { "ip", "192.0.2.7" }, { "port", 47989 } },
                           QJsonObject { { "ip", "host.example" }, { "port", 47989 } } };

        addHost(*client, host);

        QVERIFY(agree(*client, host));
        QVERIFY(!client->added.isEmpty());
        QCOMPARE(client->added.last().certificate, QByteArray::fromBase64(host.certificate.toLatin1()));
        QCOMPARE(client->added.last().addresses, QStringList("192.0.2.7:47989")); // no other one may be tried
    }

    void computerThatListensOnlyLaterIsFound()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        joinHost(*client, host, false);
        host.setOnline(true);
        s_Steady += 5;

        QTRY_VERIFY(!client->added.isEmpty() && agree(*client, host)); // nobody opened the list again
    }

    void computerIsBeingAddedUntilItAnswers()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        const QString code = showCode(*client);
        Joiner joiner(*m_Mailbox, code, host.entry(), host.device);
        joiner.send(joiner.session.join);
        joiner.send(joiner.opening());
        QCOMPARE(client->run([&]() { client->approve(client->words); }), QString());
        QVERIFY(client->join()["adding"].toBool());
        joiner.send(joiner.opening());
        host.now = s_Now;
        host.list = client->list();
        host.signature = raw(client->saved()["signature"].toString());
        host.account = keyOf(host.list);
        host.setOnline(true);
        s_Steady += 5;

        QTRY_VERIFY(!client->join()["adding"].toBool());
        QCOMPARE(client->join()["state"].toString(), QString("approved"));
    }

    void clientJoinsAClient()
    {
        const auto laptop = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*laptop, host);
        Client phone(m_Mailbox->url(), "phone");
        const QString code = showCode(*laptop);

        QCOMPARE(phone.run([&]() { phone.enterCode(code.toLower().remove('-')); }), QString());
        QTRY_COMPARE_WITH_TIMEOUT(laptop->join()["state"].toString(), QString("compare"), 10000);
        QCOMPARE(laptop->join()["name"].toString(), QString("phone"));
        QVERIFY(!laptop->join().contains("code"));
        QCOMPARE(laptop->run([&]() { laptop->approve(laptop->words); }), QString());
        const qsizetype sent = m_Mailbox->seen.size();
        QTRY_VERIFY_WITH_TIMEOUT(m_Mailbox->seen.size() > sent + 1, 10000);
        QCOMPARE(phone.state(), QString("none")); // the list may be there, but the person has not compared
        phone.confirmDigits();

        QTRY_COMPARE_WITH_TIMEOUT(phone.state(), QString("member"), 10000);
        QTRY_COMPARE(phone.added.size(), 1);
        QCOMPARE(phone.list(), laptop->list());
        QTRY_VERIFY(agree(*laptop, host) && agree(phone, host));
    }

    void wrongWordsChangeNothing()
    {
        const auto client = create("laptop");
        const QByteArray before = client->list();

        QCOMPARE(client->run([&]() { client->changeWords(OTHER_WORDS); }), QString("wrong_words"));
        QCOMPARE(client->run([&]() { client->changeWords("one two"); }), QString("bad_words"));

        QCOMPARE(client->list(), before);
    }

    void oldKeyCantUseUpTheVersions_data()
    {
        QTest::addColumn<int>("above");
        QTest::addColumn<bool>("counts");
        QTest::newRow("a possible version") << MAX_VERSION_STEP << true;
        QTest::newRow("too far") << MAX_VERSION_STEP + 1 << false;
    }

    void oldKeyCantUseUpTheVersions()
    {
        QFETCH(int, above);
        QFETCH(bool, counts);
        const auto client = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk")), attic(*m_Mailbox, "attic", certificateOf("attic"));
        addHost(*client, desk);
        addHost(*client, attic);
        const QString oldCode = client->code;
        QCOMPARE(client->run([&]() { client->remove(attic.key(), client->words); }), QString());
        const int before = readList(client->list())["version"].toInt();
        const Signed forged = withOldKey(*client, oldCode, above);
        desk.instead = [&](const QJsonObject&) {
            return QJsonObject { { "code", "current" }, { "list", QString::fromLatin1(forged.list.toBase64()) }, { "signature", hex(forged.signature) } };
        };

        const QString key = deviceNamed(*client, "desk")["key"].toString();
        QCOMPARE(client->run([&]() { client->remove(key, client->words); }), QString());

        QCOMPARE(readList(client->list())["version"].toInt(), before + (counts ? above : 0) + 1);
    }

    void newWordsAreUsedOnlyOnceThePersonHasThem()
    {
        const auto client = create("laptop");
        const QByteArray before = client->list();
        const QString words = client->words;
        client->keepsWords = false;

        QCOMPARE(client->run([&]() { client->changeWords(words); }), QString("cancelled"));

        QVERIFY(client->words != words);
        QCOMPARE(client->list(), before);
        QVERIFY(!client->busy());
    }

    // Windows would give the login of its user
    void mailboxCantAskForALogin_data()
    {
        QTest::addColumn<QByteArray>("method");
        QTest::newRow("NTLM") << QByteArray("NTLM");
        QTest::newRow("Negotiate") << QByteArray("Negotiate");
    }

    void mailboxCantAskForALogin()
    {
        QFETCH(QByteArray, method);
        const auto client = create("laptop");
        m_Mailbox->refusal = "WWW-Authenticate: " + method;

        QCOMPARE(client->run([&]() { client->showCode(); }), QString());
        QTRY_VERIFY(m_Mailbox->heads.size() >= 2); // it also comes again
        client->cancelJoin();
        client->leave();
        for (const QByteArray& head : m_Mailbox->heads) {
            QVERIFY(head.contains("authorization: bearer ") && head.count("authorization:") == 1);
        }
        m_Mailbox->heads.clear();
        QCOMPARE(client->run([&]() { client->enterCode("7KQM-4XWT-9RBC-2HNP-VD5E"); }), QString());
        QTRY_COMPARE_WITH_TIMEOUT(client->join()["reason"].toString(), QString("no_mailbox"), 15000);

        QCOMPARE(m_Mailbox->heads.size(), 3); // one for each try
        for (const QByteArray& head : m_Mailbox->heads) {
            QVERIFY(!head.contains("authorization:"));
        }
    }

    void staleWindowDoesntEraseANewerAccount()
    {
        const auto stale = create("laptop");
        Client other(m_Mailbox->url(), "laptop");
        other.leave();
        QCOMPARE(other.run([&]() { other.create(); }), QString());

        stale->leave();

        QCOMPARE(Client(m_Mailbox->url(), "laptop").state(), QString("member"));
    }

    void secondDeviceSpendsTheCode_data()
    {
        QTest::addColumn<bool>("approved");
        QTest::newRow("before the words") << false;
        QTest::newRow("after them") << true;
    }

    // Somebody saw the code
    void secondDeviceSpendsTheCode()
    {
        QFETCH(bool, approved);
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk")), thief(*m_Mailbox, "attic", certificateOf("attic"));
        const QString code = showCode(*client);
        Joiner first(*m_Mailbox, code, host.entry(), host.device), second(*m_Mailbox, code, thief.entry(), thief.device);
        first.send(first.session.join);
        first.send(first.opening());
        if (approved) {
            QCOMPARE(client->run([&]() { client->approve(client->words); }), QString());
        }
        const QByteArray before = client->list();

        QCOMPARE(second.send(second.session.join).code, QString("ended"));
        QCOMPARE(client->join()["state"].toString(), QString("failed"));
        QCOMPARE(client->join()["reason"].toString(), QString(approved ? "check_device" : "interrupted"));
        QCOMPARE(client->run([&]() { client->approve(client->words); }), QString("join_ended"));
        QCOMPARE(first.send(first.opening()).code, QString("ended"));

        QCOMPARE(client->list(), before);
        const QVariantList notices = Client(m_Mailbox->url(), "laptop").notices(); // also after a restart
        QCOMPARE(notices.size(), approved ? 1 : 0);
        if (approved) {
            QCOMPARE(notices[0].toMap(), QVariantMap({ { "what", "used_code" }, { "name", "desk" }, { "kind", "host" } }));
        }
    }

    void codeEndsWithEitherClock_data()
    {
        QTest::addColumn<qint64*>("clock");
        QTest::newRow("steady") << &s_Steady;
        QTest::newRow("asleep, or set forward") << &s_Now;
    }

    void codeEndsWithEitherClock()
    {
        QFETCH(qint64*, clock);
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        Joiner joiner(*m_Mailbox, showCode(*client), host.entry(), host.device);
        joiner.send(joiner.session.join);
        joiner.send(joiner.opening());
        s_Now -= clock == &s_Steady ? 3600 : 0; // setting the clock back doesn't give more time

        *clock += JOIN_SECONDS;

        QCOMPARE(client->run([&]() { client->approve(client->words); }), QString("join_ended"));
        QCOMPARE(namesIn(client->list()), QStringList("laptop"));
        QCOMPARE(joiner.send(joiner.opening()).code, QString("ended"));
    }

    void joinThatEndsWhileTheKeyIsMadeSignsNothing()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        Joiner joiner(*m_Mailbox, showCode(*client), host.entry(), host.device);
        joiner.send(joiner.session.join);
        joiner.send(joiner.opening());

        QCOMPARE(client->run([&]() {
            client->approve(client->words);
            client->cancelJoin();
        }), QString("join_ended"));

        QCOMPARE(namesIn(client->list()), QStringList("laptop"));
    }

    void wrongCodeFindsNobody()
    {
        Client client(m_Mailbox->url(), "laptop");

        QCOMPARE(client.run([&]() { client.enterCode("7KQM-4XWT-9RBC-2HNP-VD5"); }), QString("bad_code"));
        QCOMPARE(client.run([&]() { client.enterCode("7KQM-4XWT-9RBC-2HNP-VD5E"); }), QString());

        QTRY_COMPARE_WITH_TIMEOUT(client.join()["reason"].toString(), QString("nobody"), 15000);
    }

    // The mailbox, or somebody with the code, answers in place of the other client
    void answerOfSomebodyElseEndsTheJoin()
    {
        Client client(m_Mailbox->url(), "laptop");
        const JoinKeys keys = joinKeys(normalizeCode("7KQM-4XWT-9RBC-2HNP-VD5E", 20));
        m_Mailbox->members.insert(topicOf(keys.listen), [keys](const QByteArray& envelope) {
            const QJsonObject message = parse(openShared(JOIN, keys.request, envelope));
            return sealShared(JOIN, keys.answer, write({ { "reply_to", message["id"] }, { "code", "waiting" }, { "nonce", hex(randomBytes(32)) },
                                                         { "account", hex(randomBytes(32)) } }));
        });

        QCOMPARE(client.run([&]() { client.enterCode("7KQM-4XWT-9RBC-2HNP-VD5E"); }), QString());

        QTRY_COMPARE_WITH_TIMEOUT(client.join()["reason"].toString(), QString("interrupted"), 10000);
        QCOMPARE(client.state(), QString("none"));
    }

    void removedClientIsOut()
    {
        const auto laptop = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*laptop, host);
        Client phone(m_Mailbox->url(), "phone");
        addClient(*laptop, phone);
        QTRY_VERIFY(agree(phone, host));
        const QString oldKey = keyOf(laptop->list()), oldCode = laptop->code;

        QCOMPARE(laptop->run([&]() { laptop->remove(phone.key(), laptop->words); }), QString());

        QTRY_VERIFY(agree(*laptop, host));
        QCOMPARE(namesIn(host.list), QStringList({ "desk", "laptop" }));
        QVERIFY(keyOf(host.list) != oldKey);
        QVERIFY(laptop->code != oldCode);
        QCOMPARE(keyOf(host.list), hex(publicOf(KeyType::Sign, accountKey(normalizeWords(laptop->words), readRecoveryCode(laptop->code)))));
        QVERIFY(recoveryOf(deviceOf(readList(host.list), host.key()), host.device) == recoveryKey(readRecoveryCode(laptop->code)));
        // It can't change anything any more, and learns nothing
        const QByteArray before = phone.list();
        QCOMPARE(phone.run([&]() { phone.remove(laptop->key(), phone.words); }), QString("maybe_removed"));
        QCOMPARE(phone.run([&]() { phone.changeWords(phone.words); }), QString("maybe_removed"));
        QCOMPARE(phone.run([&]() { phone.showCode(); }), QString("maybe_removed"));
        QVERIFY(phone.join().isEmpty());
        QCOMPARE(phone.run([&]() { phone.merge(phone.words); }), QString("maybe_removed"));
        QCOMPARE(phone.list(), before);
        QVERIFY(agree(*laptop, host));
    }

    void hostThatForgotThisDeviceDoesntEraseTheAccount()
    {
        const auto laptop = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk")), attic(*m_Mailbox, "attic", certificateOf("attic"));
        addHost(*laptop, desk);
        addHost(*laptop, attic);
        attic.setOnline(false);
        desk.instead = [](const QJsonObject&) { return QJsonObject { { "code", "unknown_sender" } }; };
        QSignalSpy removed(laptop.get(), &Account::removed);

        refresh(*laptop);
        QTRY_COMPARE(laptop->state(), QString("maybe_removed"));
        QCOMPARE(laptop->doubtedBy(), QString("desk"));
        QCOMPARE(removed.count(), 0);

        // Another computer has our list, with this device
        attic.setOnline(true);
        refresh(*laptop);
        QTRY_COMPARE(laptop->state(), QString("member"));
        QCOMPARE(laptop->run([&]() { laptop->remove(desk.key(), laptop->words); }), QString()); // so a bad one can be removed
    }

    void hostThatDoesntKnowThisDeviceYetIsNoSign()
    {
        const auto laptop = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*laptop, desk);
        desk.setOnline(false);
        Client phone(m_Mailbox->url(), "phone");
        addClient(*laptop, phone);
        desk.instead = [](const QJsonObject&) { return QJsonObject { { "code", "unknown_sender" } }; };
        desk.setOnline(true);

        refresh(phone);

        QTRY_COMPARE(deviceNamed(phone, "desk")["code"].toString(), QString("unknown_sender"));
        QCOMPARE(phone.state(), QString("member"));
    }

    void everyClientTellsAComputerThatWasRemoved()
    {
        const auto laptop = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk")), attic(*m_Mailbox, "attic", certificateOf("attic"));
        addHost(*laptop, desk);
        addHost(*laptop, attic);
        Client phone(m_Mailbox->url(), "phone");
        addClient(*laptop, phone);
        QTRY_VERIFY(agree(phone, desk) && agree(phone, attic));
        attic.setOnline(false);
        QCOMPARE(laptop->run([&]() { laptop->remove(attic.key(), laptop->words); }), QString());
        QTRY_COMPARE(desk.list, laptop->list());

        refresh(phone);
        QTRY_COMPARE(phone.list(), laptop->list());
        QTRY_VERIFY(phone.unconfirmed().isEmpty()); // the other device shows the notice
        attic.setOnline(true);
        refresh(phone);

        QTRY_COMPARE(attic.list, phone.list());
        QTRY_VERIFY(phone.saved()["leaving"].toArray().isEmpty());
    }

    void addedDeviceIsToldUntilThePersonHasReadIt()
    {
        const auto laptop = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk")), attic(*m_Mailbox, "attic", certificateOf("attic"));
        addHost(*laptop, desk);
        auto phone = std::make_unique<Client>(m_Mailbox->url(), "phone");
        addClient(*laptop, *phone);
        QTRY_VERIFY(agree(*phone, desk));
        QVERIFY(phone->notices().isEmpty());
        joinHost(*laptop, attic);
        QTRY_COMPARE(desk.list, laptop->list());
        refresh(*phone);
        QTRY_COMPARE(phone->notices().size(), 1);

        phone = std::make_unique<Client>(m_Mailbox->url(), "phone");
        QCOMPARE(phone->notices(), QVariantList { QVariantMap({ { "what", "added" }, { "name", "attic" }, { "kind", "host" } }) });
        phone->noticed(phone->notices()[0].toMap());

        QVERIFY(phone->notices().isEmpty());
        phone = std::make_unique<Client>(m_Mailbox->url(), "phone");
        QVERIFY(phone->notices().isEmpty());
    }

    void computerThatRefusesIsNotUpToDate_data()
    {
        QTest::addColumn<QString>("code");
        for (const char* code : { "newer_format", "version_limit", "unknown_sender" }) {
            QTest::newRow(code) << code;
        }
    }

    void computerThatRefusesIsNotUpToDate()
    {
        QFETCH(QString, code);
        const auto client = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, desk);
        QCOMPARE(deviceNamed(*client, "desk")["confirmed"].toBool(), true);
        desk.instead = [&](const QJsonObject&) { return QJsonObject { { "code", code } }; };

        refresh(*client);

        QTRY_COMPARE(deviceNamed(*client, "desk")["code"].toString(), code);
        QCOMPARE(deviceNamed(*client, "desk")["confirmed"].toBool(), false);
        QCOMPARE(client->unconfirmed().size(), 1);

        // Silence is no confirmation, and neither is a restart
        desk.setOnline(false);
        refresh(*client);
        QTRY_COMPARE(deviceNamed(*client, "desk")["code"].toString(), QString("offline"));
        QCOMPARE(deviceNamed(*client, "desk")["confirmed"].toBool(), false);
        QCOMPARE(Client(m_Mailbox->url(), "laptop").unconfirmed().size(), 1);

        desk.instead = {};
        desk.setOnline(true);
        refresh(*client);
        QTRY_VERIFY(client->unconfirmed().isEmpty());
    }

    void removedComputerCantKeepAConflict()
    {
        const auto client = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, desk);
        QJsonObject list = readList(client->list());
        list["version"] = 50;
        const Signed own = signList(list, randomBytes(32));
        desk.instead = [&](const QJsonObject&) {
            return QJsonObject { { "code", "older" }, { "list", QString::fromLatin1(own.list.toBase64()) }, { "signature", hex(own.signature) } };
        };

        QCOMPARE(client->run([&]() { client->remove(desk.key(), client->words); }), QString());

        QTRY_COMPARE(client->unconfirmed().size(), 1);
        QTRY_COMPARE(client->unconfirmed()[0].toMap()["code"].toString(), QString("unknown_key"));
        QVERIFY(!client->conflict());
        QVERIFY(client->conflictWith().isEmpty());
        QCOMPARE(client->run([&]() { client->merge(client->words); }), QString("nothing_to_merge"));
    }

    // Only the removed computer has what the other client did
    void removedComputerCanStillShowARealConflict()
    {
        const Fork both = fork([](Fork& fork) { QCOMPARE(fork.laptop->run([&]() { fork.laptop->changeWords(fork.laptop->words); }), QString()); },
                               [](Fork& fork) { QCOMPARE(fork.phone->run([&]() { fork.phone->changeWords(fork.phone->words); }), QString()); });

        QCOMPARE(both.laptop->run([&]() { both.laptop->remove(both.attic->key(), both.laptop->words); }), QString());

        QTRY_COMPARE(both.laptop->conflictWith(), QStringList("attic"));
        QCOMPARE(both.laptop->run([&]() { both.laptop->merge(both.laptop->words); }), QString("no_match")); // it asks for the other words
    }

    void codeSaysThatNoComputerAnswered()
    {
        const auto laptop = create("laptop");
        showCode(*laptop);
        QCOMPARE(laptop->join()["unreached"].toBool(), false); // there is none
        laptop->cancelJoin();
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*laptop, desk);
        showCode(*laptop);
        QCOMPARE(laptop->join()["unreached"].toBool(), false);
        laptop->cancelJoin();
        desk.setOnline(false);

        showCode(*laptop);

        QCOMPARE(laptop->join()["unreached"].toBool(), true);
    }

    void followingListTooFarAheadIsIgnored()
    {
        const auto client = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, desk);
        const QByteArray before = client->list();
        QJsonObject list = readList(before);
        list["version"] = list["version"].toInt() + MAX_VERSION_STEP + 1;
        const Signed ahead = signList(list, accountKey(normalizeWords(client->words), readRecoveryCode(client->code)));
        desk.instead = [&](const QJsonObject&) {
            return QJsonObject { { "code", "ring_ok" }, { "list_version", list["version"] }, { "list", QString::fromLatin1(ahead.list.toBase64()) }, { "signature", hex(ahead.signature) } };
        };

        refresh(*client);

        QTRY_COMPARE(deviceNamed(*client, "desk")["code"].toString(), QString("version_limit"));
        QCOMPARE(client->list(), before);
    }

    void accountIsErasedWhenThisDeviceWasRemoved_data()
    {
        QTest::addColumn<bool>("replaced");
        QTest::newRow("the only window") << false;
        QTest::newRow("another window has a newer account") << true;
    }

    // No host of ours sends a list to a device that isn't in it, but one may
    void accountIsErasedWhenThisDeviceWasRemoved()
    {
        QFETCH(bool, replaced);
        const auto laptop = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*laptop, host);
        Client phone(m_Mailbox->url(), "phone");
        addClient(*laptop, phone);
        QCOMPARE(laptop->run([&]() { laptop->remove(phone.key(), laptop->words); }), QString());
        QTRY_VERIFY(agree(*laptop, host));
        host.instead = [&](const QJsonObject&) {
            return QJsonObject { { "code", "ring_ok" }, { "list_version", 99 }, { "list", QString::fromLatin1(host.list.toBase64()) }, { "signature", hex(host.signature) } };
        };
        QSignalSpy removed(&phone, &Account::removed);
        const QByteArray newer = QSettings().value("account-laptop").toByteArray();

        refresh(phone);
        if (replaced) {
            QSettings().setValue("account-phone", newer);
        }

        QTRY_COMPARE(removed.count(), 1);
        QCOMPARE(phone.state(), QString("none"));
        if (replaced) {
            QCOMPARE(QSettings().value("account-phone").toByteArray(), newer);
        }
        else {
            QCOMPARE(phone.saved().keys(), QStringList("notices")); // no key is left
        }
    }

    void removalOfThisDeviceIsToldUntilThePersonHasReadIt()
    {
        const QVariantMap removed { { "what", "removed" } };
        QSettings().setValue("account-phone", REMOVED);
        Client phone(m_Mailbox->url(), "phone");
        QCOMPARE(phone.state(), QString("none"));
        QCOMPARE(phone.notices(), QVariantList { removed });

        phone.noticed(removed);

        QVERIFY(phone.notices().isEmpty());
        QVERIFY(!QSettings().contains("account-phone"));
    }

    void nextAccountKeepsTheNoticeThatTheLastOneIsGone()
    {
        const QVariantList removed { QVariantMap { { "what", "removed" } } };
        QSettings().setValue("account-laptop", REMOVED);
        QSettings().setValue("account-phone", REMOVED);
        const auto laptop = create("laptop");
        Client phone(m_Mailbox->url(), "phone");

        addClient(*laptop, phone);

        QCOMPARE(laptop->notices(), removed);
        QCOMPARE(phone.notices(), removed);
        QCOMPARE(Client(m_Mailbox->url(), "phone").notices(), removed);
    }

    void deviceKeyWithoutAListIsDamage()
    {
        QSettings().setValue("account-laptop", QByteArray("{\"device\":\"00\",\"notices\":[]}"));

        QCOMPARE(Client(m_Mailbox->url(), "laptop").state(), QString("damaged")); // it may have the only seed
    }

    void hostThatWasOfflineIsToldLater()
    {
        const auto laptop = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk")), attic(*m_Mailbox, "attic", certificateOf("attic"));
        addHost(*laptop, desk);
        addHost(*laptop, attic);
        attic.setOnline(false);

        QCOMPARE(laptop->run([&]() { laptop->remove(attic.key(), laptop->words); }), QString());
        QCOMPARE(laptop->run([&]() { laptop->changeWords(laptop->words); }), QString());

        QTRY_COMPARE(laptop->unconfirmed().size(), 1);
        QCOMPARE(laptop->unconfirmed()[0].toMap()["name"].toString(), QString("attic"));
        QCOMPARE(laptop->unconfirmed()[0].toMap()["removed"].toBool(), true);
        attic.setOnline(true);
        refresh(*laptop);
        QTRY_VERIFY(laptop->unconfirmed().isEmpty());
        QCOMPARE(attic.list, laptop->list()); // so it knows that it is out
    }

    void dismissedComputerIsStillTold()
    {
        const auto laptop = create("laptop");
        AccountHost attic(*m_Mailbox, "attic", certificateOf("attic"));
        addHost(*laptop, attic);
        laptop->dismiss(attic.key()); // only a removed one
        attic.setOnline(false);
        m_Mailbox->missed.clear();
        QCOMPARE(laptop->run([&]() { laptop->remove(attic.key(), laptop->words); }), QString());
        QCOMPARE(laptop->unconfirmed().size(), 1);

        laptop->dismiss(attic.key());

        QVERIFY(laptop->unconfirmed().isEmpty());
        QVERIFY(laptop->hiddenUnconfirmed());
        QCOMPARE(laptop->run([&]() { laptop->changeWords(laptop->words); }), QString());
        QVERIFY(laptop->unconfirmed().isEmpty()); // also after another change
        Client again(m_Mailbox->url(), "laptop");
        QVERIFY(again.unconfirmed().isEmpty());
        // Asked once and sent two lists. One still on its way would tell it in place of the restarted client
        QTRY_VERIFY(m_Mailbox->missed[attic.topic()] >= 3);
        attic.setOnline(true);
        refresh(again);
        QTRY_COMPARE(attic.list, again.list());
        QTRY_VERIFY(again.saved()["leaving"].toArray().isEmpty());
        QVERIFY(!again.hiddenUnconfirmed());
    }

    void sheetComesBackUntilItIsConfirmed()
    {
        auto client = create("laptop");
        QCOMPARE(client->unsavedCode(), client->code);
        QVERIFY(!QSettings().value("account-laptop").toString().contains(client->words.split(' ')[0] + ' '));

        Client again(m_Mailbox->url(), "laptop"); // after a crash
        QCOMPARE(again.unsavedCode(), client->code);
        again.confirmSheet();

        QCOMPARE(again.unsavedCode(), QString());
        QCOMPARE(Client(m_Mailbox->url(), "laptop").unsavedCode(), QString());
        QCOMPARE(again.state(), QString("member"));
    }

    void eachNewSheetHasToBeConfirmed()
    {
        const auto laptop = create("laptop");
        laptop->confirmSheet();
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*laptop, desk);
        QCOMPARE(laptop->unsavedCode(), QString()); // the same sheet

        // With new words the person says so before they count
        QCOMPARE(laptop->run([&]() { laptop->changeWords(laptop->words); }), QString());
        QCOMPARE(laptop->unsavedCode(), QString());

        QCOMPARE(laptop->run([&]() { laptop->remove(desk.key(), laptop->words); }), QString());
        QCOMPARE(laptop->unsavedCode(), laptop->code);
    }

    // Its code is the only one that the old sheet can be saved from
    void newWordsThatDontComeKeepTheUnsavedSheet()
    {
        const auto laptop = create("laptop");
        const QString code = laptop->code;
        laptop->answersSheet = false;
        QSignalSpy sheet(laptop.get(), &Account::sheetMade);
        laptop->changeWords(laptop->words);
        QVERIFY(sheet.wait(30000));

        laptop->confirmSheet(); // too early: the change still waits
        QCOMPARE(laptop->run([&]() { laptop->confirmWords(false); }), QString("cancelled"));

        QCOMPARE(laptop->unsavedCode(), code);
    }

    void anotherDevicesSheetReplacesTheUnsavedOne()
    {
        const auto laptop = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*laptop, desk);
        Client phone(m_Mailbox->url(), "phone");
        addClient(*laptop, phone);
        QVERIFY(!laptop->unsavedCode().isEmpty());
        QCOMPARE(phone.unsavedCode(), QString());

        QCOMPARE(phone.run([&]() { phone.changeWords(phone.words); }), QString());
        QTRY_VERIFY(agree(phone, desk));
        refresh(*laptop);

        QTRY_COMPARE(laptop->list(), phone.list());
        QCOMPARE(laptop->unsavedCode(), QString());
    }

    void savedSheetIsForItsOwnerOnly()
    {
        const auto client = create("laptop");

        const QString path = client->sheetFile().toLocalFile();
        QFile old(path); // one that everybody may read
        QVERIFY(old.open(QIODevice::WriteOnly));
        old.close();
        QVERIFY(client->sheetFile().toLocalFile() != path);

        QCOMPARE(client->saveSheet(QUrl::fromLocalFile(path), "one"), QDir::toNativeSeparators(path));

        QCOMPARE(QFileInfo(path).dir().entryList({ "*.tmp" }), QStringList());
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("one"));
        QVERIFY(QFileInfo(path).fileName().endsWith("-recovery-2027-01-15.txt"));
#ifdef Q_OS_WIN32
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        LPWSTR text = nullptr;
        QCOMPARE(GetNamedSecurityInfoW(reinterpret_cast<LPCWSTR>(path.utf16()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr, &descriptor), DWORD(ERROR_SUCCESS));
        QVERIFY(ConvertSecurityDescriptorToStringSecurityDescriptorW(descriptor, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr));
        QCOMPARE(QString::fromWCharArray(text), QString("D:P(A;;FA;;;OW)"));
        LocalFree(text);
        LocalFree(descriptor);
#else
        const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        QVERIFY(!(QFile::permissions(path) & others));
#endif
    }

    void sheetThatCantBeSavedHasNoPath()
    {
        QFile file(m_Dir.filePath("no folder"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(!RecoverySheet::save(file.fileName() + "/x", "one"));
        QVERIFY(!RecoverySheet::save(QString(), "one"));
    }

    void wrongClockGetsASecondTry()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        client->added.clear();
        host.now += 7200;

        refresh(*client);

        QTRY_COMPARE(client->added.size(), 1);
    }

    void clockAnswerIsFollowedOnlyOnce()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        host.received.clear();
        host.instead = [](const QJsonObject&) { return QJsonObject { { "code", "clock" }, { "now", 5 } }; };

        refresh(*client);

        QTRY_COMPARE(deviceNamed(*client, "desk")["code"].toString(), QString("clock"));
        QCOMPARE(host.received.size(), 2);
    }

    void hostileMailboxGainsNothing_data()
    {
        QTest::addColumn<QString>("trick");
        for (const char* trick : { "drops", "cuts", "changes", "reflects", "repeats an old answer", "answers with nothing", "answers too much" }) {
            QTest::newRow(trick) << trick;
        }
    }

    void hostileMailboxGainsNothing()
    {
        QFETCH(QString, trick);
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        QByteArray old;
        m_Mailbox->onAnswer = [&](QByteArray& answer) { old = answer; };
        addHost(*client, host);
        const QByteArray before = client->list(), first = old;
        client->added.clear();
        m_Mailbox->onAnswer = [&](QByteArray& answer) {
            if (trick == "drops") {
                answer.clear();
            }
            else if (trick == "cuts") {
                answer.chop(1);
            }
            else if (trick == "changes") {
                answer[70] = char(answer[70] ^ 1);
            }
            else if (trick == "reflects") {
                answer = m_Mailbox->seen.last();
            }
            else if (trick == "repeats an old answer") {
                answer = first;
            }
            else if (trick == "answers with nothing") {
                answer = "x";
            }
            else {
                answer.append(QByteArray(MAX_ENVELOPE, 'x'));
            }
        };

        refresh(*client);

        QTRY_VERIFY(QStringList({ "no_answer", "no_mailbox" }).contains(deviceNamed(*client, "desk")["code"].toString()));
        QVERIFY(client->added.isEmpty());
        QCOMPARE(client->list(), before);
        QVERIFY(!client->conflict());
    }

    void hostileHostGainsNothing_data()
    {
        QTest::addColumn<QString>("trick");
        QTest::addColumn<bool>("conflict"); // it can only make the client ask for the words
        QTest::newRow("a list of its own") << "own" << true;
        QTest::newRow("a changed list") << "changed" << false;
        QTest::newRow("no list") << "none" << false;
        QTest::newRow("an old list, again and again") << "old" << false;
        QTest::newRow("a newer format") << "format" << false;
    }

    void hostileHostGainsNothing()
    {
        QFETCH(QString, trick);
        QFETCH(bool, conflict);
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        const Signed old { host.list, host.signature };
        QCOMPARE(client->run([&]() { client->changeWords(client->words); }), QString());
        QTRY_VERIFY(agree(*client, host));
        const QByteArray before = client->list();

        Signed sent = old;
        if (trick == "own") {
            QJsonObject list = readList(before);
            const Secret seed = randomBytes(16);
            QJsonObject self = deviceOf(list, client->key());
            self["seed"] = hex(sealSecret("seed", seed, raw(client->key())));
            list["devices"] = QJsonArray { self, deviceOf(list, host.key()), QJsonObject { { "kind", "client" }, { "name", "thief" }, { "certificate", certificateOf("attic") },
                                                                                          { "key", hex(randomBytes(32)) }, { "seed", hex(randomBytes(64)) } } };
            list["version"] = 50;
            sent = signList(list, randomBytes(32));
        }
        else if (trick == "changed") {
            sent.list = QByteArray(before).replace("\"laptop\"", "\"lapdog\"");
        }
        else if (trick == "none") {
            sent = {};
        }
        else if (trick == "format") {
            sent.list = "{\"format\":2}";
        }
        host.received.clear();
        host.instead = [&](const QJsonObject& request) {
            return QJsonObject { { "code", request["type"] == "ring" ? "ring_ok" : "older" }, { "list_version", 50 }, { "addresses", "x" },
                                 { "list", QString::fromLatin1(sent.list.toBase64()) }, { "signature", hex(sent.signature) } };
        };

        refresh(*client);
        QTRY_VERIFY(host.received.size() >= 2);
        QTRY_COMPARE(client->conflict(), conflict);
        QCOMPARE(client->conflictWith(), conflict ? QStringList("desk") : QStringList());
        if (conflict) {
            QCOMPARE(client->unconfirmed().size(), 1);
            QCOMPARE(client->unconfirmed()[0].toMap()["code"].toString(), QString("conflict"));
        }
        QVERIFY(client->questions().isEmpty());
        QCOMPARE(client->run([&]() { client->merge(client->words); }), QString(conflict ? "no_match" : "nothing_to_merge"));
        QCOMPARE(client->list(), before);

        // It can't stop a change either
        QCOMPARE(client->run([&]() { client->remove(host.key(), client->words); }), QString());
        QCOMPARE(namesIn(client->list()), QStringList("laptop"));
        QVERIFY(host.received.size() < 20);
    }

    // The words of one side were changed twice, so its list has the higher version and the added computer would be lost
    void addedComputerSurvivesTheOtherEdits()
    {
        AccountHost shed(*m_Mailbox, "shed", certificateOf("tablet"));
        const Fork both = fork([&](Fork& fork) { joinHost(*fork.laptop, shed); }, [](Fork& fork) {
            QCOMPARE(fork.phone->run([&]() { fork.phone->changeWords(fork.phone->words); }), QString());
            QCOMPARE(fork.phone->run([&]() { fork.phone->changeWords(fork.phone->words); }), QString());
        }, 2);

        refresh(*both.laptop);

        QTRY_VERIFY(both.laptop->conflict());
        QVERIFY(namesIn(both.laptop->list()).contains("shed"));
        QCOMPARE(both.laptop->run([&]() { both.laptop->changeWords(both.laptop->words); }), QString("merge_first"));
        QCOMPARE(both.laptop->run([&]() { both.laptop->merge(both.laptop->words); }), QString("no_match"));
        QCOMPARE(both.laptop->run([&]() { both.laptop->merge(both.laptop->words, both.phone->words); }), QString());
        QCOMPARE(both.laptop->words, both.phone->words);
        QCOMPARE(namesIn(both.laptop->list()), QStringList({ "attic", "desk", "laptop", "phone", "shed" }));
        QTRY_VERIFY(agree(*both.laptop, *both.attic) && agree(*both.laptop, *both.desk) && agree(*both.laptop, shed));
        refresh(*both.phone);
        QTRY_VERIFY(agree(*both.phone, *both.desk));
    }

    void twoReplacedKeysGiveAThird()
    {
        const Fork both = fork([](Fork& fork) { QCOMPARE(fork.laptop->run([&]() { fork.laptop->changeWords(fork.laptop->words); }), QString()); },
                               [](Fork& fork) { QCOMPARE(fork.phone->run([&]() { fork.phone->changeWords(fork.phone->words); }), QString()); });
        const QStringList words { both.laptop->words, both.phone->words };
        const QStringList keys { keyOf(both.laptop->list()), keyOf(both.phone->list()) };

        refresh(*both.laptop);

        QTRY_VERIFY(both.laptop->conflict());
        QVERIFY(both.laptop->questions().isEmpty()); // it could be made up
        QCOMPARE(both.laptop->run([&]() { both.laptop->merge(words[0], words[1]); }), QString());
        QVERIFY(!keys.contains(keyOf(both.laptop->list())));
        QVERIFY(!words.contains(both.laptop->words));
        QCOMPARE(keyOf(both.laptop->list()), hex(publicOf(KeyType::Sign, accountKey(normalizeWords(both.laptop->words), readRecoveryCode(both.laptop->code)))));
        QTRY_VERIFY(agree(*both.laptop, *both.attic) && agree(*both.laptop, *both.desk));
        refresh(*both.phone);
        QTRY_VERIFY(agree(*both.phone, *both.desk));
    }

    // The words prove one list, and then the host sends another one
    void provenListCantBeSwapped()
    {
        const Fork both = fork([](Fork& fork) { QCOMPARE(fork.laptop->run([&]() { fork.laptop->changeWords(fork.laptop->words); }), QString()); },
                               [](Fork& fork) { QCOMPARE(fork.phone->run([&]() { fork.phone->changeWords(fork.phone->words); }), QString()); });
        QJsonObject list = readList(both.attic->list);
        list["version"] = list["version"].toInt() + 1;
        const Signed forged = signList(list, randomBytes(32));
        refresh(*both.laptop);
        QTRY_VERIFY(both.laptop->conflict());
        const QByteArray before = both.laptop->list();
        both.laptop->answersSheet = false;
        QSignalSpy sheet(both.laptop.get(), &Account::sheetMade);
        QSignalSpy finished(both.laptop.get(), &Account::finished);
        both.laptop->merge(QString(both.laptop->words), both.phone->words);
        QVERIFY(sheet.wait(30000));

        both.attic->instead = [&](const QJsonObject& request) {
            return QJsonObject { { "code", request["type"] == "ring" ? "ring_ok" : "swapped" }, { "list_version", list["version"] },
                                 { "list", QString::fromLatin1(forged.list.toBase64()) }, { "signature", hex(forged.signature) } };
        };
        refresh(*both.laptop);
        QTRY_COMPARE(deviceNamed(*both.laptop, "attic")["code"].toString(), QString("swapped"));
        both.laptop->confirmWords(true);

        QVERIFY(finished.wait(30000));
        QCOMPARE(finished.last()[0].toString(), QString("no_match"));
        QCOMPARE(both.laptop->list(), before);
    }

    void removalOfTheOtherSideIsAsked_data()
    {
        QTest::addColumn<bool>("stays");
        QTest::newRow("stays") << true;
        QTest::newRow("goes") << false;
    }

    void removalOfTheOtherSideIsAsked()
    {
        QFETCH(bool, stays);
        AccountHost shed(*m_Mailbox, "shed", certificateOf("tablet"));
        const Fork both = fork([&](Fork& fork) { joinHost(*fork.laptop, shed); }, [](Fork& fork) {
            QCOMPARE(fork.phone->run([&]() { fork.phone->remove(fork.desk->key(), fork.phone->words); }), QString());
        });
        refresh(*both.laptop);
        QTRY_VERIFY(both.laptop->conflict());
        const QByteArray before = both.laptop->list();
        const Signed theirs { both.attic->list, both.attic->signature };

        QCOMPARE(both.laptop->run([&]() { both.laptop->merge(both.laptop->words); }), QString("undecided"));
        QCOMPARE(both.laptop->list(), before);
        QCOMPARE(both.laptop->questions().size(), 1);
        const QVariantMap question = both.laptop->questions()[0].toMap();
        QCOMPARE(question["name"].toString(), QString("desk"));
        QCOMPARE(question["added"].toBool(), false);
        both.laptop->answer(question["key"].toString(), stays);
        QCOMPARE(both.laptop->run([&]() { both.laptop->merge(both.laptop->words); }), QString());

        QCOMPARE(namesIn(both.laptop->list()), stays ? QStringList({ "attic", "desk", "laptop", "phone", "shed" }) : QStringList({ "attic", "laptop", "phone", "shed" }));
        QTRY_VERIFY(agree(*both.laptop, *both.attic) && agree(*both.laptop, shed) && agree(*both.laptop, *both.desk));

        // A host that goes on with the other list has nothing new
        both.attic->instead = [&](const QJsonObject&) {
            return QJsonObject { { "code", "older" }, { "list", QString::fromLatin1(theirs.list.toBase64()) }, { "signature", hex(theirs.signature) } };
        };
        QCOMPARE(both.laptop->run([&]() { both.laptop->remove(both.attic->key(), both.laptop->words); }), QString());
    }

    void recoversWithTheNewestList()
    {
        auto laptop = create("laptop");
        AccountHost desk(*m_Mailbox, "desk", certificateOf("desk")), attic(*m_Mailbox, "attic", certificateOf("attic"));
        addHost(*laptop, desk);
        addHost(*laptop, attic);
        desk.setOnline(false);
        attic.setOnline(true);
        Client tablet(m_Mailbox->url(), "tablet");
        addClient(*laptop, tablet);
        QTRY_COMPARE(attic.list, laptop->list());
        desk.setOnline(true); // the first to answer, and it missed the tablet
        QVERIFY(desk.list != attic.list);
        const QString words = laptop->words, code = laptop->code;
        laptop.reset();

        Client phone(m_Mailbox->url(), "phone");
        QCOMPARE(phone.run([&]() { phone.recover(code, OTHER_WORDS); }), QString("wrong_words"));
        QCOMPARE(phone.run([&]() { phone.recover(recoveryCode(randomBytes(16)), words); }), QString("offline"));
        QCOMPARE(phone.state(), QString("none"));
        QCOMPARE(phone.run([&]() { phone.recover(code, words); }), QString());

        QCOMPARE(namesIn(phone.list()), QStringList({ "attic", "desk", "laptop", "phone", "tablet" }));
        QTRY_VERIFY(agree(phone, desk) && agree(phone, attic));
    }

    // The device that shows the code would sign itself out
    void joinerCantTakeThePlaceOfThisDevice()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("laptop"));
        Joiner joiner(*m_Mailbox, showCode(*client), host.entry(), host.device);
        joiner.send(joiner.session.join);
        joiner.send(joiner.opening());

        QCOMPARE(client->run([&]() { client->approve(client->words); }), QString("this_device"));

        QCOMPARE(namesIn(client->list()), QStringList("laptop"));
    }

    void olderListOfAnotherWindowIsNotWritten()
    {
        const auto client = create("laptop");
        Client other(m_Mailbox->url(), "laptop");
        QCOMPARE(other.run([&]() { other.changeWords(client->words); }), QString());
        const QByteArray newest = other.list();

        QCOMPARE(client->run([&]() { client->changeWords(other.words); }), QString()); // it reads the newest first

        QVERIFY(leadsTo(readList(client->list())["links"].toArray(), keyOf(newest), keyOf(client->list())));
    }

    // Both clients through the program that is the mailbox
    void clientsJoinThroughTheRealMailbox()
    {
        const QString node = QStandardPaths::findExecutable("node");
        if (node.isEmpty()) {
            QSKIP("Node is not installed");
        }
        QProcess mailbox;
        mailbox.start(node, { QString(ACCOUNT_VECTORS) + "/../../mailbox/node.mjs", "--port", "0" });
        QVERIFY(mailbox.waitForReadyRead(30000));
        const QString line = QString::fromLatin1(mailbox.readLine()).trimmed();
        Client laptop(QUrl(line.mid(line.indexOf("http"))), "laptop"), phone(QUrl(line.mid(line.indexOf("http"))), "phone");
        QCOMPARE(laptop.run([&]() { laptop.create(); }), QString());

        addClient(laptop, phone);

        QCOMPARE(phone.list(), laptop.list());
        mailbox.closeWriteChannel();
        QVERIFY(mailbox.waitForFinished(30000));
    }

    void computerWithAnotherCertificateIsShown()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        client->pins = false;

        addHost(*client, host);

        QCOMPARE(deviceNamed(*client, "desk")["otherCertificate"].toBool(), true);
    }

    void unreachableComputerIsAskedOnceAMinute()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        const QSslCertificate certificate(QByteArray::fromBase64(host.certificate.toLatin1()), QSsl::Der);
        s_Steady += 60;
        host.received.clear();
        client->added.clear();

        client->hostUnreachable(certificate);
        client->hostUnreachable(certificate);
        client->hostUnreachable(QSslCertificate());

        QTRY_COMPARE(client->added.size(), 1);
        QCOMPARE(host.received, QStringList("ring"));
    }

    void tunnelIsOnlyForAComputerWithoutAnAddressThatAnswers_data()
    {
        QTest::addColumn<bool>("answers");
        QTest::addColumn<bool>("pins");
        QTest::addColumn<bool>("hasAddresses");
        QTest::addColumn<int>("tunnels");
        QTest::newRow("one answers") << true << true << true << 0;
        QTest::newRow("none answers") << false << true << true << 1;
        QTest::newRow("it has none") << true << true << false << 1;
        QTest::newRow("another certificate is known") << false << false << true << 0;
    }

    void tunnelIsOnlyForAComputerWithoutAnAddressThatAnswers()
    {
        QFETCH(bool, answers);
        QFETCH(bool, pins);
        QFETCH(bool, hasAddresses);
        QFETCH(int, tunnels);
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        QVERIFY(client->tunnels.isEmpty());
        client->answers = answers;
        client->pins = pins;
        if (!hasAddresses) {
            host.addresses = {};
        }
        s_Steady += 60;
        host.received.clear();
        QSignalSpy changed(client.get(), &Account::changed);

        client->hostUnreachable(QSslCertificate(QByteArray::fromBase64(host.certificate.toLatin1()), QSsl::Der));

        QTRY_VERIFY(!host.received.isEmpty() && !changed.isEmpty()); // the answer has been handled
        QCOMPARE(int(client->tunnels.size()), tunnels);
    }

    void computerThatStaysAwayIsAskedOnceMoreAfterTheMinute_data()
    {
        QTest::addColumn<bool>("offline");
        QTest::addColumn<int>("rings");
        QTest::newRow("still away") << true << 1;
        QTest::newRow("back") << false << 0;
    }

    void computerThatStaysAwayIsAskedOnceMoreAfterTheMinute()
    {
        QFETCH(bool, offline);
        QFETCH(int, rings);
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        client->offline = offline;
        const QSslCertificate certificate(QByteArray::fromBase64(host.certificate.toLatin1()), QSsl::Der);
        s_Steady += 60;
        client->added.clear();
        client->hostUnreachable(certificate);
        QTRY_COMPARE(client->added.size(), 1);
        host.received.clear();

        s_Steady += 59;
        client->retry();
        QVERIFY(host.received.isEmpty());
        s_Steady += 1;
        client->retry();
        QTRY_COMPARE(int(client->added.size()), 1 + rings);
        s_Steady += 600;
        client->retry();

        QCOMPARE(int(host.received.count("ring")), rings);
    }

    // As ComputerManager::addAccountHost() and the list of computers do: what is announced offline is asked for
    void computerThatIsNeverReachedIsNotAskedForever()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        const QSslCertificate certificate(QByteArray::fromBase64(host.certificate.toLatin1()), QSsl::Der);
        NvComputer computer;
        computer.serverCert = certificate;
        client->offline = true;
        client->answers = false;
        client->onAdd = [&](const QSslCertificate& added) {
            if (pinCertificate(computer, added).value()) {
                client->hostUnreachable(added);
            }
        };
        s_Steady += 60;
        client->added.clear();

        client->hostUnreachable(certificate);
        QTRY_COMPARE(client->tunnels.size(), 1);
        s_Steady += 60;
        client->retry();
        QTRY_COMPARE(client->tunnels.size(), 2);
        host.received.clear();
        s_Steady += 600;
        client->retry();
        QVERIFY(!QTest::qWaitFor([&]() { return !host.received.isEmpty(); }, 300));
    }

    void onlyANewCertificateIsNews()
    {
        const auto read = [](const char* name) { return QSslCertificate(QByteArray::fromBase64(certificateOf(name).toLatin1()), QSsl::Der); };
        NvComputer computer;

        QCOMPARE(pinCertificate(computer, read("desk")), std::optional(true));
        QCOMPARE(pinCertificate(computer, read("desk")), std::optional(false));
        QCOMPARE(pinCertificate(computer, read("attic")), std::optional<bool>());
        QCOMPARE(computer.serverCert, read("desk"));
    }

    void withoutTheMailboxAComputerIsAskedAgainSoon()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        client->offline = true;
        s_Steady += 60;
        client->added.clear();
        const quint16 port = m_Mailbox->serverPort();
        m_Mailbox->close();
        client->hostUnreachable(QSslCertificate(QByteArray::fromBase64(host.certificate.toLatin1()), QSsl::Der));
        QTRY_COMPARE_WITH_TIMEOUT(deviceNamed(*client, "desk")["code"].toString(), QString("no_mailbox"), 10000);
        QVERIFY(m_Mailbox->listen(QHostAddress::LocalHost, port));

        s_Steady += 5;
        client->retry();

        QTRY_COMPARE(client->added.size(), 1);
    }

    void computerIsAskedAgainSoonIfTheMailboxSaidNothing()
    {
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        client->offline = true;
        s_Steady += 60;
        client->added.clear();
        m_Mailbox->drops = true;
        client->hostUnreachable(QSslCertificate(QByteArray::fromBase64(host.certificate.toLatin1()), QSsl::Der));
        QTRY_COMPARE(deviceNamed(*client, "desk")["code"].toString(), QString("no_mailbox"));
        m_Mailbox->drops = false;

        s_Steady += 9;
        client->retry();
        QVERIFY(client->added.isEmpty());
        s_Steady += 1;
        client->retry();

        QTRY_COMPARE(client->added.size(), 1);
    }

    void leavingClosesTheTunnels()
    {
        const auto client = create("laptop");
        client->closings = 0;

        client->leave();

        QCOMPARE(client->closings, 1);
    }

    void accountThatAnotherWindowLeftClosesTheTunnels()
    {
        const auto client = create("laptop");
        client->closings = 0;
        QSettings().remove("account-laptop");
        s_Steady += 60;

        client->refresh();

        QCOMPARE(client->closings, 1);
    }

    void logHasNoSecrets()
    {
        s_Log.clear();
        const auto previous = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& text) { s_Log.append(text); });
        const auto client = create("laptop");
        AccountHost host(*m_Mailbox, "desk", certificateOf("desk"));
        addHost(*client, host);
        client->run([&]() { client->changeWords("one two"); });
        const QJsonObject secrets = client->saved();
        QSettings().setValue("account-laptop", "x");
        Client broken(m_Mailbox->url(), "laptop");
        qInstallMessageHandler(previous);

        QCOMPARE(broken.state(), QString("damaged"));
        QCOMPARE(broken.run([&]() { broken.create(); }), QString("damaged")); // it could be the only seed
        const QString log = s_Log.join('\n').toLower();
        QVERIFY(log.contains("the saved account is not usable: malformed"));
        for (const QString& secret : { client->words, client->code, client->code.left(4), host.topic(), host.key(), secrets["device"].toString(), secrets["seed"].toString() }) {
            QVERIFY(!secret.isEmpty() && !log.contains(secret.toLower()));
        }
    }
};

REGISTER_TEST(TestAccount)
#include "tst_account.moc"
