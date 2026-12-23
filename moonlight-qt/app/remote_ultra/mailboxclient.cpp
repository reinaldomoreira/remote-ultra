#include "mailboxclient.h"
#include "internet.h"

#include <QFile>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QRegularExpression>

using namespace AccountFormat;

#define ANSWER_TIMEOUT_MS 20000 // the mailbox itself waits 10 s for a listener
#define PING_INTERVAL_MS 60000
#define MAX_DELAY_MS (5 * 60 * 1000)
#define CLOSE_REPLACED 4000
#define TAG_BYTES 16

QUrl MailboxClient::address()
{
    QFile file(":/remote_ultra/brand.json");
    const QJsonObject brand = file.open(QIODevice::ReadOnly) ? parse(file.readAll()) : QJsonObject();
    return address(brand["mailbox"].toString(), qEnvironmentVariable("REMOTE_ULTRA_MAILBOX"));
}

QUrl MailboxClient::address(const QString& ours, const QString& forTests)
{
    // Any other address would let a variable redirect a real account
    static const QRegularExpression loopback("\\Ahttp://(127\\.0\\.0\\.1|\\[::1\\]):[0-9]{1,5}\\z");
    static const QRegularExpression origin("\\Ahttps://[a-z0-9.-]+(:[0-9]{1,5})?\\z");
    return QUrl(loopback.match(forTests).hasMatch() ? forTests : origin.match(ours).hasMatch() ? ours : QString());
}

MailboxClient::MailboxClient(const QUrl& address, QObject* parent)
    : QObject(parent),
      m_Address(address)
{
}

void MailboxClient::post(const QString& topic, const QByteArray& envelope, std::function<void(int, const QByteArray&)> done)
{
    if (!Internet::allowed() || m_Address.isEmpty()) {
        QTimer::singleShot(0, this, [done = std::move(done)]() { done(0, {}); });
        return;
    }

    QNetworkRequest request(QUrl(m_Address.toString() + "/v1/" + topic));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
    request.setTransferTimeout(ANSWER_TIMEOUT_MS);
    // It can't send this program elsewhere, nor mark it
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);

    QNetworkReply* reply = m_Network.post(request, envelope);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received) {
        if (received > MAX_ENVELOPE) {
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [reply, done = std::move(done)]() {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 200) {
            const bool complete = reply->error() == QNetworkReply::NoError;
            done(complete ? 200 : 0, complete ? reply->readAll() : QByteArray());
        }
        else {
            done(status, {});
        }
    });
}

MailboxListener::MailboxListener(const QUrl& address, const Secret& secret, std::function<QByteArray(const QByteArray&)> answer, QObject* parent)
    : QObject(parent),
      m_Address(address),
      m_Secret(secret),
      m_Answer(std::move(answer))
{
    m_Socket.setMaxAllowedIncomingFrameSize(TAG_BYTES + MAX_ENVELOPE);
    m_Socket.setMaxAllowedIncomingMessageSize(TAG_BYTES + MAX_ENVELOPE);
    m_Socket.setOutgoingFrameSize(TAG_BYTES + MAX_ENVELOPE); // the mailbox may refuse a message in fragments

    m_Again.setSingleShot(true);
    connect(&m_Again, &QTimer::timeout, this, &MailboxListener::open);
    connect(&m_Socket, &QWebSocket::connected, this, [this]() {
        m_Since.start();
        m_Alive = true;
        emit listening();
    });
    connect(&m_Socket, &QWebSocket::disconnected, this, &MailboxListener::closed);
    connect(&m_Socket, &QWebSocket::binaryMessageReceived, this, &MailboxListener::receive);
    connect(&m_Socket, &QWebSocket::pong, this, [this]() { m_Alive = true; });

    // Also ends an attempt that hangs
    m_Ping.setInterval(PING_INTERVAL_MS);
    connect(&m_Ping, &QTimer::timeout, this, [this]() {
        if (!m_Alive || !Internet::allowed()) {
            m_Socket.abort();
            return;
        }
        m_Alive = false;
        m_Socket.ping();
    });

    open();
}

MailboxListener::~MailboxListener()
{
    m_Socket.disconnect(this);
}

void MailboxListener::open()
{
    if (!Internet::allowed()) {
        closed(); // the user may allow it again
        return;
    }

    QUrl url(m_Address.toString() + "/v1/" + topicOf(m_Secret));
    url.setScheme(m_Address.scheme() == "https" ? "wss" : "ws");
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_Secret.toHex());
    m_Since.invalidate();
    m_Alive = false;
    m_Ping.start();
    m_Socket.open(request);
}

void MailboxListener::closed()
{
    m_Ping.stop();
    if (!m_Again.isActive()) {
        m_Again.start(waitMs(m_DelayMs, m_Since.isValid() ? m_Since.elapsed() : 0, m_Socket.closeCode(), QRandomGenerator::global()->generateDouble()));
    }
}

int MailboxListener::waitMs(int& delayMs, qint64 lastedMs, int closeCode, double random)
{
    if (closeCode == CLOSE_REPLACED) {
        return MAX_DELAY_MS;
    }
    if (lastedMs >= MAX_DELAY_MS) {
        delayMs = 1000;
    }
    const int wait = delayMs + int(delayMs * random / 2);
    delayMs = qMin(delayMs * 2, MAX_DELAY_MS);
    return wait;
}

void MailboxListener::receive(const QByteArray& frame)
{
    const QByteArray answer = frame.size() > TAG_BYTES ? m_Answer(frame.mid(TAG_BYTES)) : QByteArray();
    if (!answer.isEmpty()) {
        m_Socket.sendBinaryMessage(frame.left(TAG_BYTES) + answer);
    }
}
