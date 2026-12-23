#include "runner.h"

#include "backend/nvhttp.h"
#include "remote_ultra/clipboardworker.h"

#include <QBuffer>
#include <QImage>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>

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

    struct Client : NvHTTP
    {
        explicit Client(const Host& host) :
            NvHTTP(NvAddress(QHostAddress(QHostAddress::LocalHost), host.server.serverPort()), 0, QSslCertificate(), true)
        {
            m_BaseUrlHttps = host.url(); // the same code path without a certificate
        }
    };
}

class TestNvHttp : public QObject
{
    Q_OBJECT

private slots:
    void neverSignsInToAHost_data()
    {
        QTest::addColumn<QByteArray>("scheme");
        QTest::addColumn<bool>("clipboard");
        for (const char* scheme : { "NTLM", "Negotiate" }) {
            QTest::addRow("%s, host requests", scheme) << QByteArray(scheme) << false;
            QTest::addRow("%s, clipboard", scheme) << QByteArray(scheme) << true;
        }
    }

    void neverSignsInToAHost()
    {
        QFETCH(QByteArray, scheme);
        QFETCH(bool, clipboard);
        Host host("401 Unauthorized", "WWW-Authenticate: " + scheme + "\r\n");

        if (clipboard) {
            ClipboardWorker worker(host.url(), QSslConfiguration(), QSslCertificate(), "token");
            QSignalSpy stopped(&worker, &ClipboardWorker::stopped);
            worker.start();
            QTRY_COMPARE(stopped.count(), 1);
        }
        else {
            QVERIFY_EXCEPTION_THROWN(Client(host).getServerInfo(NvHTTP::NVLL_NONE), QtNetworkReplyException);
        }

        QVERIFY(!host.requests.isEmpty());
        for (const QByteArray& request : host.requests) {
            QVERIFY(!request.contains("\r\nauthorization:"));
        }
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
};

REGISTER_TEST(TestNvHttp)
#include "tst_nvhttp.moc"
