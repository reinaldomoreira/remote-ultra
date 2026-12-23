#include "runner.h"

#include "backend/nvhttp.h"
#include "remote_ultra/clipboardworker.h"
#include "remote_ultra/microphone.h"

#include <QBuffer>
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

    // Answers with an empty list, over TLS
    struct TlsHost : QTcpServer
    {
        QSslCertificate cert;
        QSslKey key;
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
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 25\r\n\r\n<root status_code=\"200\"/>");
                }
            });
            connect(socket, &QSslSocket::disconnected, this, [this]() { closed++; });
            socket->startServerEncryption();
        }
    };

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
