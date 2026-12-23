#pragma once

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QUrl>

#include <functional>

// What every request to our resources on the host's paired HTTPS server has in common.
namespace HostRequest
{
    // Accepts only the certificate pinned when pairing, as NvHTTP does. onMismatch must abort the requests: it is
    // called before anything is sent to a server with another certificate.
    void pinCertificate(QNetworkAccessManager* nam, const QSslCertificate& serverCert, std::function<void()> onMismatch);

    // timeoutMs: without any byte received. idleSeconds: how long the connection stays open for the next request.
    QNetworkRequest create(const QUrl& url, const QSslConfiguration& sslConfig, const QByteArray& token, int timeoutMs,
                           int idleSeconds = 0);
}
