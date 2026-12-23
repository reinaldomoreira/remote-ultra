#include "clipboardworker.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDebug>
#include <QNetworkProxy>
#include <QThread>
#include <QTimer>
#include <QtEndian>

#include <cstring>
#include <functional>
#include <memory>

#define MARKER_FORMAT "application/x-remote-ultra"
#define SEQ_HEADER "X-Remote-Ultra-Clipboard"
#define TEXT_TYPE "text/plain; charset=utf-8"
#define PNG_TYPE "image/png"

// How Qt names the Windows formats that have no MIME type
#define WINDOWS_FORMAT(name) "application/x-qt-windows-mime;value=\"" name "\""

bool ClipboardData::isSensitive(const QMimeData& mime)
{
    if (mime.hasFormat(WINDOWS_FORMAT("ExcludeClipboardContentFromMonitorProcessing")) ||
        mime.hasFormat(WINDOWS_FORMAT("Clipboard Viewer Ignore"))) {
        return true;
    }

    // DWORDs. Anything but a readable non-zero value counts as a refusal.
    for (const char* format : { WINDOWS_FORMAT("CanIncludeInClipboardHistory"),
                                WINDOWS_FORMAT("CanUploadToCloudClipboard") }) {
        if (mime.hasFormat(format)) {
            const QByteArray value = mime.data(format);
            if (value.count('\0') == value.size()) {
                return true;
            }
        }
    }

    return false;
}

QByteArray ClipboardData::sessionToken(const QByteArray& rikey)
{
    return QCryptographicHash::hash("remote-ultra-clipboard-v1" + rikey, QCryptographicHash::Sha256).toHex();
}

std::optional<ClipboardItem> ClipboardData::fromMime(const QMimeData& mime)
{
    if (mime.hasFormat(MARKER_FORMAT) || isSensitive(mime)) {
        return std::nullopt;
    }

    // Copied files also offer their names as text and an icon as image
    for (const QUrl& url : mime.urls()) {
        if (url.isLocalFile()) {
            return std::nullopt;
        }
    }

    ClipboardItem item;
    if (mime.hasFormat("text/plain")) {
        item.text = mime.text();
    }
    if (item.text.isEmpty() && mime.hasImage()) {
        item.image = qvariant_cast<QImage>(mime.imageData());
    }
    if (item.text.isEmpty() && item.image.isNull()) {
        return std::nullopt;
    }
    return item;
}

QMimeData* ClipboardData::toMime(const ClipboardItem& item)
{
    auto mime = new QMimeData;
    if (item.image.isNull()) {
        mime->setText(item.text);
    }
    else {
        mime->setImageData(item.image);
    }
    mime->setData(MARKER_FORMAT, "1");
    return mime;
}

std::optional<ClipboardItem> ClipboardData::decode(const QByteArray& contentType, const QByteArray& body)
{
    if (body.isEmpty() || body.size() > MAX_BODY_BYTES) {
        return std::nullopt;
    }

    ClipboardItem item;
    if (contentType.startsWith("text/plain")) {
        item.text = QString::fromUtf8(body);
        return item;
    }

    // Signature, IHDR length and name, then width and height
    static const char header[] = "\x89PNG\r\n\x1a\n\0\0\0\rIHDR";
    if (contentType != PNG_TYPE || body.size() < 24 || memcmp(body.constData(), header, 16) != 0) {
        return std::nullopt;
    }
    const quint64 width = qFromBigEndian<quint32>(body.constData() + 16);
    const quint64 height = qFromBigEndian<quint32>(body.constData() + 20);
    if (width * height > quint64(MAX_PIXELS) || !item.image.loadFromData(body, "PNG")) {
        return std::nullopt;
    }
    return item;
}

std::optional<QByteArray> ClipboardData::encode(const ClipboardItem& item)
{
    QByteArray body;
    if (item.image.isNull()) {
        body = item.text.toUtf8();
    }
    else {
        QBuffer buffer(&body);
        if (qint64(item.image.width()) * item.image.height() > MAX_PIXELS || !item.image.save(&buffer, "PNG")) {
            return std::nullopt;
        }
    }

    if (body.isEmpty() || body.size() > MAX_BODY_BYTES) {
        return std::nullopt;
    }
    return body;
}

ClipboardWorker::ClipboardWorker(const QUrl& hostUrl, const QSslConfiguration& sslConfig,
                                 const QSslCertificate& serverCert, const QByteArray& token) :
    m_Url(hostUrl),
    m_SslConfig(sslConfig),
    m_ServerCert(serverCert),
    m_Token(token)
{
    m_Url.setPath("/remote-ultra/clipboard");
}

void ClipboardWorker::start()
{
    // Created here to belong to the worker thread
    m_Nam = new QNetworkAccessManager(this);
    m_Nam->setProxy(QNetworkProxy::NoProxy);

    // Same check as NvHTTP: only the certificate pinned when pairing is accepted
    connect(m_Nam, &QNetworkAccessManager::sslErrors, this, [this](QNetworkReply* reply, const QList<QSslError>& errors) {
        for (const QSslError& error : errors) {
            if (error.certificate() != m_ServerCert) {
                return;
            }
        }
        reply->ignoreSslErrors(errors);
    });
    // A certificate from a public CA raises no error above. Nothing has been sent yet at this point.
    connect(m_Nam, &QNetworkAccessManager::encrypted, this, [this](QNetworkReply* reply) {
        if (reply->sslConfiguration().peerCertificate() != m_ServerCert) {
            stop();
        }
    });

    probe();
}

// Runs work on a thread of its own, then done on the receiver's, if it still exists: a large image takes seconds,
// and the end of the stream must not wait for it.
static void runApart(QObject* receiver, std::function<void()> work, std::function<void()> done)
{
    QThread* thread = QThread::create(std::move(work));
    QObject::connect(thread, &QThread::finished, receiver, std::move(done));
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void ClipboardWorker::send(const ClipboardItem& item, qint64 change)
{
    if (!m_Ready || m_Stopped) {
        return;
    }

    // Only the latest item matters
    const int number = ++m_Sends;
    if (m_Post) {
        m_Post->abort();
    }

    const auto body = std::make_shared<std::optional<QByteArray>>();
    const char* contentType = item.image.isNull() ? TEXT_TYPE : PNG_TYPE;
    runApart(this, [body, item, encode = m_Encode]() { *body = encode(item); },
             [this, body, contentType, change, number]() {
        if (number != m_Sends || m_Stopped) {
            return;
        }
        if (!*body) {
            qWarning() << "Clipboard item is over the size limit, not sent";
            return;
        }
        post(**body, contentType, change);
    });
}

void ClipboardWorker::post(const QByteArray& body, const char* contentType, qint64 change)
{
    QNetworkReply* reply = request(QString(), body, contentType);
    m_Post = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, change]() {
        const int status = finish(reply);
        if (status == 204) {
            emit sent(change);
        }
        else if (status != 0) {
            qWarning() << "Host refused the clipboard item:" << status;
        }
    });
}

void ClipboardWorker::setFocused(bool focused)
{
    m_Focused = focused;
}

void ClipboardWorker::fetch(quint64 seq)
{
    if (seq == 0 || seq != m_SkippedSeq) {
        return; // on its way, or replaced by a newer one
    }
    m_SkippedSeq = 0;
    m_Seq = seq - 1;
    if (m_Get) {
        m_Get->abort(); // polls again
    }
}

// Learns the current sequence number, so that content older than this stream is never delivered
void ClipboardWorker::probe()
{
    QNetworkReply* reply = request(QString());
    m_Get = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const int status = finish(reply);
        if (m_Stopped) {
            return;
        }
        if (status != 204) {
            QTimer::singleShot(m_RetryMs, this, &ClipboardWorker::probe);
            return;
        }

        m_Seq = reply->rawHeader(SEQ_HEADER).toULongLong();
        if (!m_Ready) {
            m_Ready = true;
            emit ready();
        }
        poll();
    });
}

void ClipboardWorker::poll()
{
    if (m_Stopped) {
        return;
    }

    QNetworkReply* reply = request("after=" + QString::number(m_Seq));
    m_Get = reply;
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply]() {
        const quint64 seq = reply->rawHeader(SEQ_HEADER).toULongLong();
        if (m_Stopped || seq == 0 || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            return;
        }
        emit arriving(seq);
        if (!m_Focused &&
            reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > ClipboardData::MAX_BACKGROUND_BYTES) {
            m_SkippedSeq = m_Seq = seq;
            reply->abort(); // polls again
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (qMax(received, total) > ClipboardData::MAX_BODY_BYTES) {
            stop();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const int status = finish(reply);
        if (m_Stopped) {
            return;
        }

        if (status == 200 && reply->error() == QNetworkReply::NoError) {
            m_Seq = reply->rawHeader(SEQ_HEADER).toULongLong();
            const auto item = std::make_shared<std::optional<ClipboardItem>>();
            runApart(this, [item, type = reply->header(QNetworkRequest::ContentTypeHeader).toByteArray(),
                            body = reply->readAll()]() { *item = ClipboardData::decode(type, body); },
                     [this, item, seq = m_Seq]() {
                if (*item && !m_Stopped) {
                    emit received(seq, **item);
                }
                poll();
            });
        }
        else if (reply->error() == QNetworkReply::TimeoutError || // since Qt 6
                 reply->error() == QNetworkReply::OperationCanceledError) {
            poll(); // nothing new on the host for m_IdleTimeoutMs
        }
        else {
            QTimer::singleShot(m_RetryMs, this, &ClipboardWorker::poll);
        }
    });
}

void ClipboardWorker::stop()
{
    if (m_Stopped) {
        return;
    }
    m_Stopped = true;
    emit stopped();

    for (const QPointer<QNetworkReply>& reply : { m_Get, m_Post }) {
        if (reply) {
            reply->abort();
        }
    }
}

QNetworkReply* ClipboardWorker::request(const QString& query, const QByteArray& body, const char* contentType)
{
    QUrl url(m_Url);
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setSslConfiguration(m_SslConfig);
    request.setRawHeader("X-Remote-Ultra-Session", m_Token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(m_IdleTimeoutMs); // restarts while bytes flow
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif

    // No idle connections, as in NvHTTP: a POST could pick one that the host is closing
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, -1);
#elif QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    if (contentType == nullptr) {
        return m_Nam->get(request);
    }
    request.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
    return m_Nam->post(request, body);
}

int ClipboardWorker::finish(QNetworkReply* reply)
{
    reply->deleteLater();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (m_Stopped || status == 0) {
        return 0;
    }

    // Stock hosts lack the header; 501 is a host without a desktop clipboard
    bool hasSeq;
    reply->rawHeader(SEQ_HEADER).toULongLong(&hasSeq);
    if (!hasSeq || status == 501) {
        qInfo() << "Host does not share its clipboard";
        stop();
        return 0;
    }
    return status;
}
