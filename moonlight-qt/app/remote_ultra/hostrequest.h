#pragma once

#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QUrl>

// What every request to our resources on the host's paired HTTPS server has in common.
namespace HostRequest
{
    // timeoutMs: without any byte received. idleSeconds: how long the connection stays open for the next request.
    QNetworkRequest create(const QUrl& url, const QSslConfiguration& sslConfig, const QByteArray& token, int timeoutMs,
                           int idleSeconds = 0);
}
