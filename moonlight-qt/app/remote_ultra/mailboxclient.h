#pragma once

#include "accountformat.h"

#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSslSocket>
#include <QTimer>
#include <QUrl>

#include <functional>

// The two ways to use the mailbox of docs/account-format.md, section 7. It is not trusted: whoever calls these checks
// every envelope. Nothing is sent while the user doesn't allow contact with the internet.
class MailboxClient : public QObject
{
    Q_OBJECT

public:
    // Empty while this product has no mailbox. In tests REMOTE_ULTRA_MAILBOX names one on this computer
    static QUrl address();
    static QUrl address(const QString& ours, const QString& forTests);

    explicit MailboxClient(const QUrl& address, QObject* parent = nullptr);

    // Always calls done later, with the status of the mailbox and the answer if it is 200, with 0 if nothing was sent, with
    // -1 if no answer came after that, or with -2 if the answer isn't complete. With 429 the answer is what Retry-After says
    void post(const QString& topic, const QByteArray& envelope, std::function<void(int status, const QByteArray& answer)> done);

    // Asks a host of the list at its own address, once more if its clock differs. device: our key, now: UTC seconds. done always
    // gets a code: that of the host, or why there is none, with `unreached` if the question can't have got there,
    // or `unanswered` if the mailbox said nothing, so that nobody knows
    void ask(const AccountFormat::Secret& device, const QJsonObject& host, QJsonObject request, qint64 now,
             std::function<void(const QJsonObject&)> done, bool again = false);
    static QString statusCode(int status);

private:
    const QUrl m_Address;
    QNetworkAccessManager m_Network;
    int m_Posts = 0; // on their way
};

// Answers what comes to the address of a secret, until it is destroyed.
// Not with QWebSocket: to a 401 that asks for Negotiate it gives the login of the computer's user, without a way to stop it.
class MailboxListener : public QObject
{
    Q_OBJECT

public:
    // answer: empty to give none
    MailboxListener(const QUrl& address, const AccountFormat::Secret& secret, std::function<QByteArray(const QByteArray& envelope)> answer,
                    QObject* parent = nullptr);
    ~MailboxListener() override;

    // How long to wait after a connection that ended. delayMs: that of the next time
    static int waitMs(int& delayMs, qint64 lastedMs, int closeCode, double random);

signals:
    void listening();

private:
    enum Code { BINARY = 2, CLOSE = 8, PING = 9, PONG = 10 };

    void open();
    void greet();
    void read();
    bool takeFrame();
    void send(Code code, QByteArray payload);
    void closed();
    void receive(const QByteArray& message);

    const QUrl m_Address;
    const AccountFormat::Secret m_Secret;
    const std::function<QByteArray(const QByteArray&)> m_Answer;
    QSslSocket m_Socket;
    QByteArray m_Key; // of this connection
    QByteArray m_Received; // not taken yet
    QByteArray m_Message; // in fragments
    int m_CloseCode = 0;
    QTimer m_Again;
    QTimer m_Ping;
    QElapsedTimer m_Since;
    bool m_Alive = false;
    int m_DelayMs = 1000;
};
