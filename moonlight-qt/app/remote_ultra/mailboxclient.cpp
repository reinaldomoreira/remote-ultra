#include "mailboxclient.h"
#include "internet.h"

#include <QCryptographicHash>
#include <QFile>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <memory>

using namespace AccountFormat;

#define ANSWER_TIMEOUT_MS 20000 // the mailbox itself waits 10 s for a listener
#define PING_INTERVAL_MS 60000
#define MAX_DELAY_MS (5 * 60 * 1000)
#define CLOSE_REPLACED 4000
#define TAG_BYTES 16
#define MAX_HEAD 8192
#define MAX_FRAME (TAG_BYTES + MAX_ENVELOPE)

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
    // It can't send this program elsewhere, nor mark it
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    // Nor ask for the login of the computer's user, which Qt would give for NTLM and Negotiate
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);

    QNetworkReply* reply = m_Network.post(request, envelope);
    m_Posts++;
    // For all of it: the timeout of Qt starts again with each byte
    QTimer::singleShot(ANSWER_TIMEOUT_MS, reply, &QNetworkReply::abort);
    const auto sent = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::uploadProgress, reply, [sent](qint64 bytes) { *sent = *sent || bytes > 0; });
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received) {
        if (received > MAX_ENVELOPE) {
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, sent, done = std::move(done)]() {
        reply->deleteLater();
        m_Posts--;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 200) {
            const bool complete = reply->error() == QNetworkReply::NoError;
            done(complete ? 200 : -2, complete ? reply->readAll() : QByteArray());
        }
        else {
            if (status == 0 && m_Posts == 0) { // it would leave the others without an answer
                m_Network.clearConnectionCache(); // or the next request may go over the same dead connection
            }
            done(status == 0 && *sent ? -1 : status, status == 429 ? reply->rawHeader("Retry-After") : QByteArray());
        }
    });
}

QString MailboxClient::statusCode(int status)
{
    return status == 404 ? "offline" : status == 504 ? "no_answer" : status == 429 ? "limited" : "no_mailbox";
}

void MailboxClient::ask(const Secret& device, const QJsonObject& host, QJsonObject request, qint64 now, std::function<void(const QJsonObject&)> done, bool again)
{
    const QString id = hex(randomBytes(16));
    request["id"] = id;
    request["ts"] = now;
    QByteArray envelope;
    try {
        envelope = sealDevice(device, raw(host["key"].toString()), write(request));
    } catch (const Refusal&) {
        QTimer::singleShot(0, this, [done]() { done({ { "code", "no_answer" } }); }); // a key of low order
        return;
    }
    post(host["topic"].toString(), envelope, [=](int status, const QByteArray& body) {
        QJsonObject answer { { "code", statusCode(status) } };
        if (status == 200) {
            try {
                answer = readAnswer(device, host["key"].toString(), id, body);
            } catch (const Refusal&) {
                answer["code"] = "no_answer"; // somebody else's, or the mailbox made it up
            }
        }
        answer.remove("unreached"); // not for the host to say
        answer.remove("unanswered");
        if (status == -1) {
            answer["unanswered"] = true;
        }
        if (status == 0 || status == 404 || status == 429) {
            answer["unreached"] = true;
        }
        const qint64 hostTime = answer["now"].toInteger(-1);
        if (answer["code"] == "clock" && hostTime >= 0 && !again) {
            ask(device, host, request, hostTime, done, true);
        }
        else {
            done(answer);
        }
    });
}

MailboxListener::MailboxListener(const QUrl& address, const Secret& secret, std::function<QByteArray(const QByteArray&)> answer, QObject* parent)
    : QObject(parent),
      m_Address(address),
      m_Secret(secret),
      m_Answer(std::move(answer))
{
    m_Socket.setReadBufferSize(MAX_FRAME);
    m_Again.setSingleShot(true);
    connect(&m_Again, &QTimer::timeout, this, &MailboxListener::open);
    connect(&m_Socket, &QSslSocket::readyRead, this, &MailboxListener::read);
    connect(&m_Socket, &QSslSocket::stateChanged, this, [this](QAbstractSocket::SocketState state) {
        if (state == QAbstractSocket::UnconnectedState) {
            closed();
        }
    });
    if (m_Address.scheme() == "https") {
        connect(&m_Socket, &QSslSocket::encrypted, this, &MailboxListener::greet);
    }
    else {
        connect(&m_Socket, &QSslSocket::connected, this, &MailboxListener::greet);
    }

    // Also ends an attempt that hangs
    m_Ping.setInterval(PING_INTERVAL_MS);
    connect(&m_Ping, &QTimer::timeout, this, [this]() {
        if (!m_Alive || !Internet::allowed()) {
            m_Socket.abort();
            return;
        }
        m_Alive = false;
        send(PING, {});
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

    m_Since.invalidate();
    m_Alive = false;
    m_CloseCode = 0;
    m_Received.clear();
    m_Message.clear();
    m_Ping.start();
    if (m_Address.scheme() == "https") {
        m_Socket.connectToHostEncrypted(m_Address.host(), quint16(m_Address.port(443)));
    }
    else {
        m_Socket.connectToHost(m_Address.host(), quint16(m_Address.port()));
    }
}

void MailboxListener::greet()
{
    m_Key = randomBytes(16).toBase64();
    m_Socket.write("GET /v1/" + topicOf(m_Secret).toLatin1() + " HTTP/1.1\r\nHost: " + m_Address.authority().toLatin1() +
                   "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " + m_Key +
                   "\r\nAuthorization: Bearer " + m_Secret.toHex() + "\r\n\r\n");
}

void MailboxListener::read()
{
    if (m_Socket.state() != QAbstractSocket::ConnectedState) {
        return; // it is closing
    }
    m_Received += m_Socket.readAll();
    if (!m_Since.isValid()) {
        const auto end = m_Received.indexOf("\r\n\r\n");
        if (end < 0) {
            if (m_Received.size() > MAX_HEAD) {
                m_Socket.abort();
            }
            return;
        }
        const QByteArray accept = QCryptographicHash::hash(m_Key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1).toBase64();
        const QString head = QString::fromLatin1(m_Received.left(end)) + "\r\n";
        if (!head.startsWith("HTTP/1.1 101 ") ||
                !head.contains(QRegularExpression("\r\nsec-websocket-accept:[ \t]*" + QRegularExpression::escape(accept) + "[ \t]*\r\n", QRegularExpression::CaseInsensitiveOption))) {
            m_Socket.abort();
            return;
        }
        m_Received.remove(0, end + 4);
        m_Since.start();
        m_Alive = true;
        emit listening();
    }
    while (m_Socket.state() == QAbstractSocket::ConnectedState && takeFrame()) {
    }
}

// RFC 6455, section 5.2. False if there is no whole frame yet
bool MailboxListener::takeFrame()
{
    if (m_Received.size() < 2) {
        return false;
    }
    const uchar first = uchar(m_Received[0]);
    const uchar second = uchar(m_Received[1]); // a server doesn't mask, so the highest bit is an error too
    const int code = first & 0x0f;
    const bool last = first & 0x80;
    const int more = second == 126 ? 2 : second == 127 ? 8 : 0;
    if (m_Received.size() < 2 + more) {
        return false;
    }
    quint64 length = second;
    if (more) {
        length = 0;
        for (int i = 0; i < more; i++) {
            length = length << 8 | uchar(m_Received[2 + i]);
        }
    }
    const bool control = code >= CLOSE;
    if (first & 0x70 || second > 127 || length > quint64(control ? 125 : MAX_FRAME - m_Message.size()) || (control && !last)) {
        m_Socket.abort();
        return false;
    }
    if (m_Received.size() < 2 + more + qsizetype(length)) {
        return false;
    }
    const QByteArray payload = m_Received.mid(2 + more, qsizetype(length));
    m_Received.remove(0, 2 + more + qsizetype(length));

    if (code == PING) {
        send(PONG, payload);
    }
    else if (code == PONG) {
        m_Alive = true;
    }
    else if (code == CLOSE) {
        m_CloseCode = payload.size() < 2 ? 0 : uchar(payload[0]) << 8 | uchar(payload[1]);
        m_Socket.disconnectFromHost();
    }
    else if (code <= BINARY) { // text is none of the mailbox's, and drops itself as no envelope
        m_Message += payload;
        if (last) {
            receive(std::exchange(m_Message, {}));
        }
    }
    else {
        m_Socket.abort();
    }
    return true;
}

void MailboxListener::send(Code code, QByteArray payload)
{
    const auto size = payload.size();
    QByteArray frame(1, char(0x80 | code));
    const int more = size < 126 ? 0 : size < 65536 ? 2 : 8;
    frame.append(char(0x80 | (more == 0 ? int(size) : more == 2 ? 126 : 127)));
    for (int i = more - 1; i >= 0; i--) {
        frame.append(char(quint64(size) >> (8 * i)));
    }
    const QByteArray mask = randomBytes(4);
    for (qsizetype i = 0; i < size; i++) {
        payload[i] = char(payload[i] ^ mask[i % 4]);
    }
    m_Socket.write(frame + mask + payload);
    if (m_Socket.bytesToWrite() + m_Socket.encryptedBytesToWrite() > 2 * MAX_FRAME) {
        m_Socket.abort(); // it asks without reading the answers
    }
}

void MailboxListener::closed()
{
    m_Ping.stop();
    if (!m_Again.isActive()) {
        m_Again.start(waitMs(m_DelayMs, m_Since.isValid() ? m_Since.elapsed() : 0, m_CloseCode, QRandomGenerator::global()->generateDouble()));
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

void MailboxListener::receive(const QByteArray& message)
{
    if (!Internet::allowed()) {
        m_Socket.abort();
        return;
    }
    const QByteArray answer = message.size() > TAG_BYTES ? m_Answer(message.mid(TAG_BYTES)) : QByteArray();
    if (!answer.isEmpty()) {
        send(BINARY, message.left(TAG_BYTES) + answer); // in one frame: the mailbox may refuse fragments
    }
}
