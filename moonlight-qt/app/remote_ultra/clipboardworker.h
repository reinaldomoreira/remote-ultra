#pragma once

#include "hostrequest.h"

#include <QImage>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QUrl>

#include <optional>

struct ClipboardItem
{
    QString text;
    QImage image; // null for a text item
    QByteArray png {}; // the image as PNG, where the clipboard works with it (Linux)

    bool isText() const { return image.isNull() && png.isEmpty(); }
};

namespace ClipboardData
{
    constexpr auto MARKER_FORMAT = "application/x-remote-ultra"; // carried by everything we write
    constexpr qint64 MAX_BODY_BYTES = 16 * 1024 * 1024;
    constexpr qint64 MAX_BACKGROUND_BYTES = 1024 * 1024; // larger ones wait until the window has focus
    constexpr qint64 MAX_PIXELS = 36 * 1000 * 1000; // above 8K

    // Ties the requests to one stream. rikey: the 16 bytes of its remote input key.
    QByteArray sessionToken(const QByteArray& rikey);

    // Whether its owner asked for it not to be recorded or synchronized. Windows formats only.
    bool isSensitive(const QMimeData& mime);

    // Empty when there is nothing to share, or it must stay here: written by us, marked as sensitive, files.
    std::optional<ClipboardItem> fromMime(const QMimeData& mime);

    // The same for Linux, which reads the clipboard format by format. fetch returns nothing if it fails.
    std::optional<ClipboardItem> fromFormats(const QStringList& formats, const std::function<QByteArray(const char*)>& fetch);

    // Marked, so that fromMime() never returns it to its origin.
    QMimeData* toMime(const ClipboardItem& item);

    // Both enforce the limits. PNG sizes are read from the header, before decoding.
    std::optional<ClipboardItem> decode(const QByteArray& contentType, const QByteArray& body);
    std::optional<QByteArray> encode(const ClipboardItem& item);
}

// Exchanges clipboard items with the host over its paired HTTPS server. Lives on its own thread and never
// touches the clipboard.
class ClipboardWorker : public QObject
{
    Q_OBJECT

public:
    ClipboardWorker(const QUrl& hostUrl, const QSslConfiguration& sslConfig, const QSslCertificate& serverCert,
                    const QByteArray& token);

    void start();
    // identity: what sent() reports once the host has the item
    void send(const ClipboardItem& item, const QByteArray& identity);

    // A window in the background skips the content of large items, so that several windows don't download
    // the same one at once. fetch() asks for the item that was skipped.
    void setFocused(bool focused);
    void fetch(quint64 seq);

    // Changed only by the tests
    int m_StartDelayMs = HostRequest::START_DELAY_MS;
    int m_RetryMs = 5000;
    int m_NoDesktopRetryMs = 30000; // until someone logs in on the host; some desktops never share theirs
    int m_IdleTimeoutMs = 60000;
    decltype(&ClipboardData::encode) m_Encode = &ClipboardData::encode;

signals:
    void ready(); // the host shares its clipboard
    void arriving(quint64 seq); // the host has a new item; received() follows unless it is skipped
    void received(quint64 seq, const ClipboardItem& item);
    void sent(const QByteArray& identity);
    void failed(const QString& notice); // a copied item did not reach the host. For the overlay.
    void stopped(); // it does not, or no longer

private:
    void probe();
    void poll();
    void stop();
    void post(const QByteArray& body, const char* contentType, const QByteArray& identity);
    QNetworkReply* request(const QString& query, const QByteArray& body = {}, const char* contentType = nullptr);

    // HTTP status, or 0 if there was no answer. Stops the worker if the host does not share its clipboard.
    int finish(QNetworkReply* reply);

    QUrl m_Url;
    QSslConfiguration m_SslConfig;
    QSslCertificate m_ServerCert;
    QByteArray m_Token;

    QNetworkAccessManager* m_Nam = nullptr;
    QPointer<QNetworkReply> m_Get;
    QPointer<QNetworkReply> m_Post;
    quint64 m_Seq = 0;
    quint64 m_SkippedSeq = 0;
    int m_Sends = 0;
    bool m_Focused = false;
    bool m_Ready = false;
    bool m_Stopped = false;
};
