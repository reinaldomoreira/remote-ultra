#pragma once

#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QUrl>

// What every request to our resources on the host's paired HTTPS server has in common.
namespace HostRequest
{
    // From the start of the stream to the first request of a feature: connecting takes the processor from the first frames
    constexpr int START_DELAY_MS = 1000;

    // timeoutMs: without any byte received. idleSeconds: how long the connection stays open for the next request.
    QNetworkRequest create(const QUrl& url, const QSslConfiguration& sslConfig, const QByteArray& token, int timeoutMs,
                           int idleSeconds = 0);
}
