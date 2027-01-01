#pragma once

#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

#include <functional>

// Answers each request with what onRequest returns; an empty answer holds it.
class FakeHost : public QTcpServer
{
public:
    struct Request
    {
        QByteArray line; // "GET /path"
        QByteArray head;
        QByteArray body;
    };

    std::function<QByteArray(const Request&)> onRequest;
    QList<Request> requests;
    bool keepsConnections = false;
    int connections = 0;
    QSslCertificate certificate; // with one it speaks TLS
    QSslKey key;

    FakeHost()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket* socket = nextPendingConnection();
            connections++;
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { read(socket); });
        });
    }

    QUrl url() const
    {
        return QUrl((certificate.isNull() ? "http://127.0.0.1:" : "https://127.0.0.1:") + QString::number(serverPort()));
    }

    static QByteArray answer(const QByteArray& status, const QByteArray& headers, const QByteArray& body = {})
    {
        return "HTTP/1.1 " + status + "\r\n" + headers + "Connection: close\r\nContent-Length: " +
               QByteArray::number(body.size()) + "\r\n\r\n" + body;
    }

protected:
    void incomingConnection(qintptr descriptor) override
    {
        if (certificate.isNull()) {
            QTcpServer::incomingConnection(descriptor);
            return;
        }
        auto socket = new QSslSocket(this);
        socket->setSocketDescriptor(descriptor);
        socket->setLocalCertificate(certificate);
        socket->setPrivateKey(key);
        socket->startServerEncryption();
        addPendingConnection(socket);
    }

private:
    void read(QTcpSocket* socket)
    {
        const QByteArray data = socket->peek(socket->bytesAvailable());
        const auto end = data.indexOf("\r\n\r\n");
        if (end < 0) {
            return;
        }

        qint64 length = 0;
        for (const QByteArray& header : data.left(end).split('\n')) {
            if (header.toLower().startsWith("content-length:")) {
                length = header.mid(15).trimmed().toLongLong();
            }
        }
        if (data.size() < end + 4 + length) {
            return;
        }
        socket->readAll();

        const Request request { data.left(data.indexOf(" HTTP/")), data.left(end), data.mid(end + 4, length) };
        requests.append(request);
        QByteArray reply = onRequest(request);
        if (keepsConnections) {
            socket->write(reply.replace("Connection: close\r\n", ""));
        }
        else if (!reply.isEmpty()) {
            socket->write(reply);
            socket->disconnectFromHost();
        }
    }
};
