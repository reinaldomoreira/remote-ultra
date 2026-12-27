#include "runner.h"

#include "backend/nvcomputer.h"
#include "backend/nvhttp.h"
#include "remote_ultra/clipboardworker.h"
#include "remote_ultra/fileworker.h"
#include "remote_ultra/menu.h"
#include "remote_ultra/microphone.h"

#include <QBuffer>
#include <QDir>
#include <QImage>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>

#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509v3.h>

#include <memory>

namespace
{
    // Gives every request the same answer, on a connection that stays open
    struct Host
    {
        QTcpServer server;
        QByteArray answer;
        QByteArrayList requests; // the headers

        explicit Host(const QByteArray& status, const QByteArray& headers = {}, const QByteArray& body = {}) :
            answer("HTTP/1.1 " + status + "\r\n" + headers + "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body)
        {
            server.listen(QHostAddress::LocalHost);
            QObject::connect(&server, &QTcpServer::newConnection, &server, [this]() {
                QTcpSocket* socket = server.nextPendingConnection();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                    if (socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) {
                        requests.append(socket->readAll().toLower());
                        socket->write(answer);
                    }
                });
            });
        }

        QUrl url() const { return QUrl("http://127.0.0.1:" + QString::number(server.serverPort())); }
    };

    using KeyPair = std::shared_ptr<EVP_PKEY>;

    KeyPair newKeyPair()
    {
        return KeyPair(EVP_RSA_gen(2048), EVP_PKEY_free);
    }

    // Self-signed. The dates are fixed: macOS limits how long certificates newer than July 2019 last.
    QSslCertificate certificate(const KeyPair& keys, int serial, const char* name = "IP:127.0.0.1")
    {
        const std::unique_ptr<X509, decltype(&X509_free)> cert(X509_new(), X509_free);
        X509_set_version(cert.get(), 2);
        ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), serial);
        ASN1_TIME_set_string_X509(X509_getm_notBefore(cert.get()), "20190601000000Z");
        ASN1_TIME_set_string_X509(X509_getm_notAfter(cert.get()), "20991231000000Z");
        X509_set_pubkey(cert.get(), keys.get());

        const std::unique_ptr<X509_NAME, decltype(&X509_NAME_free)> subject(X509_NAME_new(), X509_NAME_free);
        X509_NAME_add_entry_by_txt(subject.get(), "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("host"), -1, -1, 0);
        X509_set_subject_name(cert.get(), subject.get());
        X509_set_issuer_name(cert.get(), subject.get());

        for (const auto& [nid, value] : { std::pair(NID_subject_alt_name, name), std::pair(NID_ext_key_usage, "serverAuth") }) {
            X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, nullptr, nid, value);
            X509_add_ext(cert.get(), extension, -1);
            X509_EXTENSION_free(extension);
        }
        X509_sign(cert.get(), keys.get(), EVP_sha256());

        QByteArray der(i2d_X509(cert.get(), nullptr), Qt::Uninitialized);
        auto out = reinterpret_cast<unsigned char*>(der.data());
        i2d_X509(cert.get(), &out);
        return QSslCertificate(der, QSsl::Der);
    }

    QSslKey privateKey(const KeyPair& keys)
    {
        QByteArray der(i2d_PrivateKey(keys.get(), nullptr), Qt::Uninitialized);
        auto out = reinterpret_cast<unsigned char*>(der.data());
        i2d_PrivateKey(keys.get(), &out);
        return QSslKey(der, QSsl::Rsa, QSsl::Der);
    }

    // Answers over TLS, with an empty list unless told otherwise
    struct TlsHost : QTcpServer
    {
        QSslCertificate cert;
        QSslKey key;
        QByteArray body = "<root status_code=\"200\"/>";
        QByteArray received; // decrypted
        int closed = 0;

        TlsHost(const QSslCertificate& cert, const KeyPair& keys) : cert(cert), key(privateKey(keys))
        {
            listen(QHostAddress::LocalHost);
        }

        void incomingConnection(qintptr descriptor) override
        {
            auto socket = new QSslSocket(this);
            socket->setSocketDescriptor(descriptor);
            socket->setLocalCertificate(cert);
            socket->setPrivateKey(key);
            connect(socket, &QSslSocket::readyRead, this, [this, socket]() {
                received += socket->readAll();
                if (received.endsWith("\r\n\r\n")) {
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                }
            });
            connect(socket, &QSslSocket::disconnected, this, [this]() { closed++; });
            socket->startServerEncryption();
        }
    };

    QByteArray serverInfo(const QByteArray& name, const QByteArray& id)
    {
        return "<root status_code=\"200\"><PairStatus>1</PairStatus><appversion>7.1.431.0</appversion>"
               "<hostname>" + name + "</hostname><mac>02:00:00:00:00:0" + id + "</mac><LocalIP>192.0.2." + id + "</LocalIP>"
               "<ExternalIP>198.51.100." + id + "</ExternalIP><ExternalPort>4000" + id + "</ExternalPort>"
               "<HttpsPort>5000" + id + "</HttpsPort><RuIPv6>2001:db8::" + id + "</RuIPv6><RuNetwork>network " + id + "</RuNetwork>"
               "<RemoteUltraPlatform>platform " + id + "</RemoteUltraPlatform></root>";
    }

    struct Client : NvHTTP
    {
        explicit Client(const Host& host) :
            NvHTTP(NvAddress(QHostAddress(QHostAddress::LocalHost), host.server.serverPort()), 0, QSslCertificate(), true)
        {
            m_BaseUrlHttps = host.url(); // the same code path without a certificate
        }
    };
}

Q_DECLARE_METATYPE(KeyPair)

class TestNvHttp : public QObject
{
    Q_OBJECT

private slots:
    void neverSignsInToAHost_data()
    {
        QTest::addColumn<QByteArray>("scheme");
        QTest::addColumn<QByteArray>("sender");
        for (const char* scheme : { "NTLM", "Negotiate" }) {
            for (const char* sender : { "host requests", "clipboard", "microphone" }) {
                QTest::addRow("%s, %s", scheme, sender) << QByteArray(scheme) << QByteArray(sender);
            }
        }
    }

    void neverSignsInToAHost()
    {
        QFETCH(QByteArray, scheme);
        QFETCH(QByteArray, sender);
        Host host("401 Unauthorized", "WWW-Authenticate: " + scheme + "\r\n");

        if (sender == "clipboard") {
            ClipboardWorker worker(host.url(), QSslConfiguration(), QSslCertificate(), "token");
            QSignalSpy stopped(&worker, &ClipboardWorker::stopped);
            worker.m_StartDelayMs = 0;
            worker.start();
            QTRY_COMPARE(stopped.count(), 1);
        }
        else if (sender == "microphone") {
            QStandardPaths::setTestModeEnabled(true);
            MicrophoneWorker worker(host.url(), QSslConfiguration(), QSslCertificate(), "key", "sign-in", {});
            MicrophoneData::State state = MicrophoneData::State::Starting;
            connect(&worker, &MicrophoneWorker::changed, &worker, [&state](MicrophoneData::State changed) { state = changed; });
            worker.start();
            worker.setWanted(true);
            QTRY_COMPARE(state, MicrophoneData::State::Off);
        }
        else {
            QVERIFY_EXCEPTION_THROWN(Client(host).getServerInfo(NvHTTP::NVLL_NONE), QtNetworkReplyException);
        }

        QVERIFY(!host.requests.isEmpty());
        for (const QByteArray& request : host.requests) {
            QVERIFY(!request.contains("\r\nauthorization:"));
        }
    }

    void nameOfAHostIsShortAndVisible()
    {
        Host host("200 OK", {}, serverInfo("Of&#x202E;fice&#10;" + QByteArray(200, 'a'), "1"));
        Client http(host);
        QCOMPARE(NvComputer(http, http.getServerInfo(NvHTTP::NVLL_NONE)).name, "Office" + QString(58, 'a'));
    }

    void staysWithTheHostThatItAsked()
    {
        Host other("200 OK", {}, "<root status_code=\"200\"/>");
        Host host("302 Found", "Location: " + other.url().toEncoded() + "/serverinfo\r\n");

        QVERIFY_EXCEPTION_THROWN(Client(host).getServerInfo(NvHTTP::NVLL_NONE), GfeHttpResponseException);

        QCOMPARE(host.requests.size(), 1);
        QVERIFY(other.requests.isEmpty());
    }

    void cleanup()
    {
        QSslConfiguration::setDefaultConfiguration(m_DefaultConfig);
        QStandardPaths::setTestModeEnabled(false);
    }

    void talksOnlyToThePairedHost_data()
    {
        const KeyPair pairedKeys = newKeyPair();
        const KeyPair otherKeys = newKeyPair();
        const QSslCertificate paired = certificate(pairedKeys, 1);
        const QSslCertificate renewed = certificate(pairedKeys, 2);
        const QSslCertificate other = certificate(otherKeys, 3);
        const QSslCertificate none;

        QTest::addColumn<QSslCertificate>("pinned");
        QTest::addColumn<QSslCertificate>("served");
        QTest::addColumn<KeyPair>("keys");
        QTest::addColumn<bool>("trusted"); // by the system
        QTest::addColumn<bool>("accepted");
        QTest::newRow("the pinned certificate") << paired << paired << pairedKeys << false << true;
        QTest::newRow("renewed with the same key") << paired << renewed << pairedKeys << false << true;
        // Sunshine's own certificate names no address
        const QSslCertificate nameless = certificate(pairedKeys, 4, "DNS:pc");
        QTest::newRow("the pinned certificate, for another name") << nameless << nameless << pairedKeys << false << true;
        QTest::newRow("renewed with the same key, for another name") << paired << nameless << pairedKeys << false << true;
        QTest::newRow("renewed with the same key, trusted") << paired << renewed << pairedKeys << true << true;
        QTest::newRow("another") << paired << other << otherKeys << false << false;
        QTest::newRow("another, trusted") << paired << other << otherKeys << true << false;
        QTest::newRow("nothing pinned") << none << other << otherKeys << false << false;
        QTest::newRow("nothing pinned, trusted") << none << other << otherKeys << true << true;
    }

    void talksOnlyToThePairedHost()
    {
        QFETCH(QSslCertificate, pinned);
        QFETCH(QSslCertificate, served);
        QFETCH(KeyPair, keys);
        QFETCH(bool, accepted);
        trustServed();
        TlsHost host(served, keys);
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), host.serverPort()), host.serverPort(), pinned, true, nullptr, pinned.isNull());

        if (accepted) {
            QCOMPARE(http.getServerInfo(NvHTTP::NVLL_NONE), QString("<root status_code=\"200\"/>"));
        }
        else {
            QVERIFY_EXCEPTION_THROWN(http.getServerInfo(NvHTTP::NVLL_NONE), QtNetworkReplyException);
            QTRY_VERIFY(host.closed > 0);
            QCOMPARE(host.received, QByteArray());
        }
    }

    void trustsNoOtherAuthorityForAPairedHost()
    {
        const KeyPair otherKeys = newKeyPair();
        const QSslCertificate other = certificate(otherKeys, 3);
        trust({ other });
        TlsHost host(other, otherKeys);
        QNetworkRequest request(QUrl("https://127.0.0.1:" + QString::number(host.serverPort())));
        request.setSslConfiguration(NvHTTP::getSslConfig(certificate(newKeyPair(), 1)));

        QNetworkAccessManager nam;
        const std::unique_ptr<QNetworkReply> reply(nam.get(request));
        QTRY_VERIFY(host.closed > 0);
        QCOMPARE(host.received, QByteArray());
    }

    void asksNothingOverHttpsBeforePairing()
    {
        const KeyPair keys = newKeyPair();
        const QSslCertificate served = certificate(keys, 1);
        trust({ served });
        TlsHost host(served, keys);
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), host.serverPort()), host.serverPort(), QSslCertificate(), true);

        QVERIFY_EXCEPTION_THROWN(http.getAppList(), QtNetworkReplyException);
        QCOMPARE(host.received, QByteArray());
    }

    void sharesTheClipboardOnlyWithThePairedHost_data()
    {
        talksOnlyToThePairedHost_data();
    }

    void sharesTheClipboardOnlyWithThePairedHost()
    {
        QFETCH(QSslCertificate, pinned);
        QFETCH(QSslCertificate, served);
        QFETCH(KeyPair, keys);
        QFETCH(bool, accepted);
        trustServed();
        TlsHost host(served, keys);
        const QUrl url("https://127.0.0.1:" + QString::number(host.serverPort()));
        ClipboardWorker worker(url, QSslConfiguration::defaultConfiguration(), pinned, "token");
        worker.m_StartDelayMs = 0;
        worker.start();

        QTRY_VERIFY(host.closed > 0);
        QCOMPARE(!host.received.isEmpty(), accepted);
    }

    void takesTheMicrophoneOnlyToThePairedHost_data()
    {
        talksOnlyToThePairedHost_data();
    }

    void takesTheMicrophoneOnlyToThePairedHost()
    {
        QFETCH(QSslCertificate, pinned);
        QFETCH(QSslCertificate, served);
        QFETCH(KeyPair, keys);
        QFETCH(bool, accepted);
        QStandardPaths::setTestModeEnabled(true);
        trustServed();
        TlsHost host(served, keys);
        const QUrl url("https://127.0.0.1:" + QString::number(host.serverPort()));
        MicrophoneWorker worker(url, QSslConfiguration::defaultConfiguration(), pinned, "key", "pinned", {});
        worker.start();
        worker.setWanted(true);

        QTRY_VERIFY(host.closed >= (accepted ? 1 : 2)); // a refused request is followed by one to turn it off
        QCOMPARE(!host.received.isEmpty(), accepted);
    }

    void exchangesFilesOnlyWithThePairedHost_data()
    {
        talksOnlyToThePairedHost_data();
    }

    void exchangesFilesOnlyWithThePairedHost()
    {
        QFETCH(QSslCertificate, pinned);
        QFETCH(QSslCertificate, served);
        QFETCH(KeyPair, keys);
        QFETCH(bool, accepted);
        trustServed();
        TlsHost host(served, keys);
        const QUrl url("https://127.0.0.1:" + QString::number(host.serverPort()));
        FileWorker worker(url, QSslConfiguration::defaultConfiguration(), pinned, "token", QDir::tempPath(), []() { return 0u; });
        worker.m_StartDelayMs = 0;
        worker.start();

        QTRY_VERIFY(host.closed > 0);
        QCOMPARE(!host.received.isEmpty(), accepted);
    }

    void logsRequestsWithoutTheirParameters_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<int>("timeoutMs");
        QTest::newRow("refused") << QByteArray("HTTP/1.1 500 No\r\nContent-Length: 0\r\n\r\n") << 0;
        QTest::newRow("not answered") << QByteArray() << 1;
    }

    void logsRequestsWithoutTheirParameters()
    {
        QFETCH(QByteArray, answer);
        QFETCH(int, timeoutMs);
        Host host("200 OK");
        host.answer = answer;
        Client client(host);
        static QString text; // the log and the error
        text.clear();
        const auto previous = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) { text += message + '\n'; });
        const auto restore = qScopeGuard([previous]() { qInstallMessageHandler(previous); });

        try {
            client.openConnectionToString(host.url(), "launch", "parameter=value", timeoutMs, NvHTTP::NVLL_VERBOSE);
        }
        catch (const QtNetworkReplyException& e) {
            text += "Error: " + e.toQString();
        }

        QVERIFY2(text.contains("Error: "), qPrintable(text));
        QVERIFY2(text.contains(host.url().toString() + "/launch"), qPrintable(text));
        QVERIFY2(!text.contains("parameter") && !text.contains("uniqueid"), qPrintable(text));
    }

    void learnsWhereAPairedHostIsOnlyOverHttps_data()
    {
        QTest::addColumn<bool>("pinned");
        QTest::addColumn<QByteArray>("overHttps");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("id"); // of the answer that counts
        QTest::addColumn<bool>("paired");
        QTest::newRow("paired") << true << serverInfo("https", "2") << "https" << QByteArray("2") << true;
        QTest::newRow("pairing removed on the host") << true << QByteArray("<root status_code=\"401\"/>") << "known" << QByteArray("1") << false;
        QTest::newRow("not paired yet") << false << QByteArray("<root status_code=\"401\"/>") << "http" << QByteArray("3") << true;
    }

    void learnsWhereAPairedHostIsOnlyOverHttps()
    {
        QFETCH(bool, pinned);
        QFETCH(QByteArray, overHttps);
        QFETCH(QString, name);
        QFETCH(QByteArray, id);
        QFETCH(bool, paired);
        const KeyPair keys = newKeyPair();
        const QSslCertificate cert = certificate(keys, 1);
        trust({});
        TlsHost https(cert, keys);
        https.body = overHttps;
        Host plain("200 OK", {}, serverInfo("http", "3"));
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), plain.server.serverPort()), https.serverPort(),
                    pinned ? cert : QSslCertificate(), true);

        NvComputer host(http, serverInfo("known", "1"));
        host.update(NvComputer(http, http.getServerInfo(NvHTTP::NVLL_NONE)));

        QCOMPARE(host.state, NvComputer::CS_ONLINE);
        QCOMPARE(host.pairState, paired ? NvComputer::PS_PAIRED : NvComputer::PS_NOT_PAIRED);
        QCOMPARE(host.appVersion, QString("7.1.431.0")); // pairing again needs it
        QCOMPARE(host.name, name);
        QCOMPARE(host.macAddress, QByteArray::fromHex("02000000000" + id));
        QCOMPARE(host.localAddress.address(), QString("192.0.2." + id));
        QCOMPARE(host.remoteAddress.address(), QString("198.51.100." + id));
        QCOMPARE(host.ipv6Address.address(), QString("2001:db8::" + id));
        QCOMPARE(host.hostNetwork, QString("network " + id));
        QCOMPARE(host.remoteUltraPlatform, QString("platform " + id));
        QCOMPARE(int(host.activeHttpsPort), overHttps.contains("401") && pinned ? int(https.serverPort()) : ("5000" + id).toInt());
        host.setRemoteAddress(QHostAddress("198.51.100.9"));
        QCOMPARE(int(host.remoteAddress.port()), ("4000" + id).toInt());
    }

    void showsTheAccessOfTheLatestAnswer_data()
    {
        QTest::addColumn<QByteArray>("field");
        QTest::addColumn<QString>("notice");
        QTest::newRow("view") << QByteArray("<RemoteUltraAccess>view</RemoteUltraAccess>")
                              << "View only: your mouse, keyboard and controllers do nothing here.";
        QTest::newRow("gamepad") << QByteArray("<RemoteUltraAccess>gamepad</RemoteUltraAccess>")
                                 << "Controllers only: your mouse and keyboard do nothing here.";
        QTest::newRow("full access or a stock host") << QByteArray() << QString();
        QTest::newRow("unknown") << QByteArray("<RemoteUltraAccess>other</RemoteUltraAccess>") << QString();
    }

    void showsTheAccessOfTheLatestAnswer()
    {
        QFETCH(QByteArray, field);
        const KeyPair keys = newKeyPair();
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), 1), 1, certificate(keys, 1), true);
        const auto answer = [&http](const QByteArray& access) {
            return NvComputer(http, serverInfo("host", "1").replace("</root>", access + "</root>"));
        };

        NvComputer host = answer("<RemoteUltraAccess>before</RemoteUltraAccess>");
        host.update(answer(field));

        QTEST(StreamMenu::accessNotice(host.remoteUltraAccess), "notice");
    }

    void latestAnswerSaysWhetherTheHostSendsCtrlAltDel()
    {
        const KeyPair keys = newKeyPair();
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), 1), 1, certificate(keys, 1), true);
        const QByteArray stock = serverInfo("host", "1");
        NvComputer host(http, stock);
        QVERIFY(!host.remoteUltraCtrlAltDel);

        host.update(NvComputer(http, QByteArray(stock).replace("</root>", "<RemoteUltraCtrlAltDel>1</RemoteUltraCtrlAltDel></root>")));
        QVERIFY(host.remoteUltraCtrlAltDel);

        host.update(NvComputer(http, stock));
        QVERIFY(!host.remoteUltraCtrlAltDel);
    }

    void tellsWhoHasAGamepadWhatTheHostLacks_data()
    {
        const QByteArray noDriver = "<RemoteUltraGamepads>no-driver</RemoteUltraGamepads>";
        const QString install = "This computer has no gamepad driver. Its owner can install it from the settings page of the host.";
        QTest::addColumn<QByteArray>("fields");
        QTest::addColumn<QString>("notice");
        QTest::newRow("no driver") << noDriver << install;
        QTest::newRow("Mac host") << QByteArray("<RemoteUltraGamepads>unsupported</RemoteUltraGamepads>")
                                  << "Gamepads don't work with a Mac host yet.";
        QTest::newRow("gamepad-only guest") << noDriver + "<RemoteUltraAccess>gamepad</RemoteUltraAccess>" << install;
        QTest::newRow("view-only guest") << noDriver + "<RemoteUltraAccess>view</RemoteUltraAccess>" << QString();
        QTest::newRow("driver there") << QByteArray("<RemoteUltraGamepads>yes</RemoteUltraGamepads>") << QString();
        QTest::newRow("host that does not say") << QByteArray() << QString();
    }

    void tellsWhoHasAGamepadWhatTheHostLacks()
    {
        QFETCH(QByteArray, fields);
        const KeyPair keys = newKeyPair();
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), 1), 1, certificate(keys, 1), true);
        const auto answer = [&http](const QByteArray& extra) {
            return NvComputer(http, serverInfo("host", "1").replace("</root>", extra + "</root>"));
        };

        NvComputer host = answer("<RemoteUltraGamepads>before</RemoteUltraGamepads>");
        host.update(answer(fields));

        QTEST(StreamMenu::gamepadNotice(host.remoteUltraGamepads, host.remoteUltraAccess), "notice");
    }

    void tellsWhyThePairedHostRefuses_data()
    {
        const QByteArray ended = "Your access to this computer has ended. Ask its owner to renew it.";
        QTest::addColumn<bool>("pinned");
        QTest::addColumn<QByteArray>("message"); // over HTTPS
        QTest::addColumn<QString>("reason");
        QTest::newRow("guest whose time ended") << true << ended << QString(ended);
        QTest::newRow("stock host") << true << QByteArray("The client is not authorized. Certificate verification failed.") << QString();
        QTest::newRow("no message") << true << QByteArray() << QString();
        QTest::newRow("not paired") << false << ended << QString();
        QTest::newRow("line breaks and other characters") << true << QByteArray("A&#10;B\xE2\x80\xAE!") << "A B!";
        QTest::newRow("too long") << true << QByteArray(1000, 'a') << QString(300, 'a');
    }

    void tellsWhyThePairedHostRefuses()
    {
        QFETCH(bool, pinned);
        QFETCH(QByteArray, message);
        QFETCH(QString, reason);
        const KeyPair keys = newKeyPair();
        const QSslCertificate cert = certificate(keys, 1);
        trust({});
        TlsHost https(cert, keys);
        https.body = "<root status_code=\"401\" status_message=\"" + message + "\"/>";
        Host plain("200 OK", {}, serverInfo("http", "3").replace("\"200\"", "\"200\" status_message=\"Over HTTP\""));
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), plain.server.serverPort()), https.serverPort(),
                    pinned ? cert : QSslCertificate(), true);

        NvComputer host(http, serverInfo("known", "1"));
        host.update(NvComputer(http, http.getServerInfo(NvHTTP::NVLL_NONE)));

        QCOMPARE(host.refusalReason, reason);
    }

    void forgetsWhyThePairedHostRefusedOnceItAccepts()
    {
        const KeyPair keys = newKeyPair();
        const QSslCertificate cert = certificate(keys, 1);
        trust({});
        TlsHost https(cert, keys);
        Host plain("200 OK", {}, serverInfo("http", "3"));
        NvHTTP http(NvAddress(QHostAddress(QHostAddress::LocalHost), plain.server.serverPort()), https.serverPort(), cert, true);
        https.body = "<root status_code=\"401\" status_message=\"Ended\"/>";
        NvComputer host(http, http.getServerInfo(NvHTTP::NVLL_NONE));
        QCOMPARE(host.refusalReason, QString("Ended"));

        https.body = serverInfo("https", "2");
        host.update(NvComputer(http, http.getServerInfo(NvHTTP::NVLL_NONE)));

        QCOMPARE(host.refusalReason, QString());
        QCOMPARE(host.pairState, NvComputer::PS_PAIRED);
    }

    void ignoresAnAnswerFromBeforePairing()
    {
        const NvAddress address(QHostAddress(QHostAddress::LocalHost), 47989);
        NvHTTP before(address, 0, QSslCertificate(), true);
        NvHTTP after(address, 0, certificate(newKeyPair(), 1), true);

        NvComputer host(after, serverInfo("known", "1"));
        QVERIFY(!host.update(NvComputer(before, serverInfo("http", "3"))));
        QCOMPARE(host.name, QString("known"));
    }

    void readsServerInfo()
    {
        const QByteArray info = "<root status_code=\"200\"><hostname>PC</hostname></root>";
        Host host("200 OK", {}, info);
        QCOMPARE(Client(host).getServerInfo(NvHTTP::NVLL_NONE), QString(info));
    }

    void readsTheAppList()
    {
        Host host("200 OK", {}, "<root status_code=\"200\"><App><AppTitle>Desktop</AppTitle><ID>1</ID></App></root>");
        const auto apps = Client(host).getAppList();
        QCOMPARE(int(apps.size()), 1);
        QCOMPARE(apps[0].name, QString("Desktop"));
    }

    void readsBoxArt()
    {
        QByteArray png;
        QBuffer buffer(&png);
        QImage image(3, 4, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(&buffer, "PNG"));
        Host host("200 OK", "Content-Type: image/png\r\n", png);
        QCOMPARE(Client(host).getBoxArt(1).size(), QSize(3, 4));
    }

private:
    // Makes the system trust these certificates and no others
    void trust(const QList<QSslCertificate>& certificates)
    {
        QSslConfiguration config = m_DefaultConfig;
        config.setCaCertificates(certificates);
        QSslConfiguration::setDefaultConfiguration(config);
    }

    void trustServed()
    {
        QFETCH(QSslCertificate, served);
        QFETCH(bool, trusted);
        trust(trusted ? QList<QSslCertificate> { served } : QList<QSslCertificate>());
    }

    const QSslConfiguration m_DefaultConfig = QSslConfiguration::defaultConfiguration();
};

REGISTER_TEST(TestNvHttp)
#include "tst_nvhttp.moc"
