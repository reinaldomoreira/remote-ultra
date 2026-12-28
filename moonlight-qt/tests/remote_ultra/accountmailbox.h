#pragma once

#include "accountvectors.h"

#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QWebSocket>
#include <QWebSocketServer>

#include <functional>

// The mailbox of docs/account-format.md, section 7, without its limits, and what a hostile one can do
class FakeMailbox : public QTcpServer
{
    Q_OBJECT

public:
    // Members inside this process, by topic. An empty answer is none
    QMultiMap<QString, std::function<QByteArray(const QByteArray&)>> members;
    // The envelopes that came by. A test may change what goes on, and what comes back
    QList<QByteArray> seen;
    std::function<void(QByteArray&)> onRequest;
    std::function<void(QByteArray&)> onAnswer;
    int connections = 0;
    bool drops = false; // the connection of each question, once it is here
    QList<QByteArray> heads; // of every HTTP request
    QByteArray refusal; // the headers of a 401 to everything
    QHash<QString, int> missed; // requests to a topic where nobody listened

    FakeMailbox() : m_WebSockets(QString(), QWebSocketServer::NonSecureMode)
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket* socket = nextPendingConnection();
            connections++;
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { read(socket); });
        });
        connect(&m_WebSockets, &QWebSocketServer::newConnection, this, [this]() {
            QWebSocket* listener = m_WebSockets.nextPendingConnection();
            listener->setParent(this);
            m_Listeners[m_Topics.takeFirst()].append(listener);
            connect(listener, &QWebSocket::binaryMessageReceived, this, [this](const QByteArray& frame) {
                if (QTcpSocket* waiting = m_Waiting.take(frame.left(16))) {
                    answer(waiting, frame.mid(16));
                }
            });
        });
    }

    QUrl url() const { return QUrl("http://127.0.0.1:" + QString::number(serverPort())); }

    // As a network that fails
    void dropListeners()
    {
        for (const auto& listeners : std::as_const(m_Listeners)) {
            for (const auto& listener : listeners) {
                if (listener) {
                    listener->abort();
                }
            }
        }
        m_Listeners.clear();
    }

private:
    static void respond(QTcpSocket* socket, const QByteArray& status, const QByteArray& body = {})
    {
        socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
    }

    void answer(QTcpSocket* socket, QByteArray envelope)
    {
        if (onAnswer) {
            onAnswer(envelope);
        }
        envelope.isEmpty() ? respond(socket, "504 Gateway Timeout") : respond(socket, "200 OK", envelope);
    }

    void read(QTcpSocket* socket)
    {
        const QByteArray data = socket->peek(socket->bytesAvailable());
        const auto end = data.indexOf("\r\n\r\n");
        if (end < 0) {
            return;
        }
        const QByteArray head = data.left(end).toLower();
        if (!refusal.isEmpty()) {
            heads.append(head);
            respond(socket, "401 Unauthorized\r\n" + refusal);
            return;
        }
        const QString topic = QString::fromLatin1(head.split(' ')[1].mid(4));
        if (head.startsWith("get")) {
            const auto secret = head.indexOf("authorization: bearer ");
            if (secret < 0 || head.contains("\norigin:") || AccountFormat::topicOf(QByteArray::fromHex(head.mid(secret + 22, 64))) != topic) {
                respond(socket, "401 Unauthorized");
                return;
            }
            socket->disconnect(this);
            m_Topics.append(topic);
            m_WebSockets.handleConnection(socket);
            return;
        }

        const auto length = head.mid(head.indexOf("content-length: ") + 16).split('\r')[0].toLongLong();
        if (data.size() < end + 4 + length) {
            return;
        }
        socket->disconnect(this);
        QByteArray envelope = data.mid(end + 4, length);
        seen.append(envelope);
        if (drops) {
            socket->abort();
            return;
        }
        if (onRequest) {
            onRequest(envelope);
        }
        for (const auto& member : members.values(topic)) {
            const QByteArray reply = member(envelope);
            if (!reply.isEmpty()) {
                answer(socket, reply);
                return;
            }
        }
        const QByteArray tag = AccountFormat::randomBytes(16);
        bool listening = false;
        for (const auto& listener : m_Listeners.value(topic)) {
            if (listener) {
                listener->sendBinaryMessage(tag + envelope);
                listening = true;
            }
        }
        if (listening) {
            m_Waiting[tag] = socket;
        }
        else {
            missed[topic]++;
            respond(socket, members.contains(topic) ? "504 Gateway Timeout" : "404 Not Found");
        }
    }

    QWebSocketServer m_WebSockets;
    QStringList m_Topics; // of connections that become a WebSocket
    QMap<QString, QList<QPointer<QWebSocket>>> m_Listeners;
    QMap<QByteArray, QPointer<QTcpSocket>> m_Waiting;
};

// A computer of an account, as far as a client sees it. It connects itself to a mailbox while it is online
class AccountHost
{
public:
    using Secret = AccountFormat::Secret;

    QString name;
    QString certificate; // base64
    Secret device = AccountFormat::randomBytes(32);
    Secret address = AccountFormat::randomBytes(32);
    QString account; // the key it trusts
    QByteArray list, signature;
    qint64 now = 0;
    QJsonArray addresses { QJsonObject { { "ip", "192.0.2.7" }, { "port", 47989 } } };
    QStringList received; // the type of each request that it understood
    // A bad host answers what it likes
    std::function<QJsonObject(const QJsonObject& request)> instead;

    AccountHost(FakeMailbox& mailbox, const QString& name, const QString& certificate) : name(name), certificate(certificate), m_Mailbox(mailbox) {}

    QString key() const { return AccountFormat::hex(publicKey()); }
    QByteArray publicKey() const { return AccountFormat::publicOf(AccountFormat::KeyType::Agree, device); }
    QString topic() const { return AccountFormat::topicOf(address); }
    QJsonObject entry() const { return { { "kind", "host" }, { "name", name }, { "certificate", certificate }, { "key", key() }, { "topic", topic() } }; }

    void setOnline(bool online)
    {
        using namespace AccountFormat;
        if (!m_Recovery.isEmpty()) {
            m_Mailbox.members.remove(topic());
            m_Mailbox.members.remove(m_Recovery); // shortcut: also the others there; the tests put one host online last
            m_Recovery.clear();
        }
        if (online) {
            const auto receive = [this](const QByteArray& envelope) { return answer(envelope); };
            m_Mailbox.members.insert(topic(), receive);
            m_Recovery = "none";
            const QJsonObject own = list.isEmpty() ? QJsonObject() : deviceOf(readList(list), key());
            if (!own.isEmpty()) {
                m_Recovery = topicOf(recoveryKeys(recoveryOf(own, device)).listen);
                m_Mailbox.members.insert(m_Recovery, receive);
            }
        }
    }

    // Section 4, and the recovery of section 6
    QByteArray answer(const QByteArray& envelope)
    {
        using namespace AccountFormat;
        try {
            if (envelope.startsWith('\3')) {
                const Recovered recovered = recoveryReceive(device, account, list, envelope);
                QJsonObject answer { { "reply_to", recovered.id }, { "code", recovered.code } };
                if (recovered.code == "recovered") {
                    attach(answer);
                }
                return sealDevice(device, recovered.to, write(answer));
            }
            const Opened opened = openDevice(device, envelope);
            const QJsonObject request = parse(opened.text);
            received.append(request["type"].toString());
            QJsonObject answer = instead ? instead(request) : receive(opened.sender, request);
            answer["reply_to"] = request["id"];
            return sealDevice(device, raw(opened.sender), write(answer));
        } catch (const Refusal&) {
            return {};
        }
    }

private:
    void attach(QJsonObject& answer) const
    {
        answer["list"] = QString::fromLatin1(list.toBase64());
        answer["signature"] = AccountFormat::hex(signature);
    }

    QJsonObject receive(const QString& sender, const QJsonObject& request)
    {
        using namespace AccountFormat;
        const QJsonObject mine = readList(list);
        const bool member = deviceOf(mine, sender)["kind"] == "client";
        const auto brought = readSigned(request);
        if (!member && !brought) {
            return { { "code", "unknown_sender" } };
        }
        if (qAbs(request["ts"].toInteger() - now) > 600) {
            return { { "code", "clock" }, { "now", now } };
        }
        if (request["type"] == "ring") {
            return { { "code", "ring_ok" }, { "list_version", mine["version"] }, { "network", "" }, { "addresses", addresses } };
        }
        QJsonObject answer { { "code", "current" } };
        if (brought) {
            const QString code = judgeList(account, list, brought->list, brought->signature);
            if (code == "accepted") {
                list = brought->list;
                signature = brought->signature;
                account = readList(list)["key"].toString();
                if (deviceOf(readList(list), key()).isEmpty()) {
                    setOnline(false); // it has left, and never answers again
                }
            }
            answer["code"] = code == "accepted" || member ? code : "unknown_sender";
            if (code == "accepted" || code == "same" || !member) {
                return answer;
            }
        }
        attach(answer);
        return answer;
    }

    FakeMailbox& m_Mailbox;
    QString m_Recovery;
};
