#include "hostrequest.h"

#include <QNetworkProxy>
#include <QNetworkReply>

void HostRequest::pinCertificate(QNetworkAccessManager* nam, const QSslCertificate& serverCert, std::function<void()> onMismatch)
{
    nam->setProxy(QNetworkProxy::NoProxy);

    QObject::connect(nam, &QNetworkAccessManager::sslErrors, nam, [serverCert](QNetworkReply* reply, const QList<QSslError>& errors) {
        for (const QSslError& error : errors) {
            if (error.certificate() != serverCert) {
                return;
            }
        }
        reply->ignoreSslErrors(errors);
    });
    // A certificate from a public CA raises no error above. Nothing has been sent yet at this point.
    QObject::connect(nam, &QNetworkAccessManager::encrypted, nam, [serverCert, onMismatch = std::move(onMismatch)](QNetworkReply* reply) {
        if (reply->sslConfiguration().peerCertificate() != serverCert) {
            onMismatch();
        }
    });
}

QNetworkRequest HostRequest::create(const QUrl& url, const QSslConfiguration& sslConfig, const QByteArray& token, int timeoutMs,
                                    int idleSeconds)
{
    QNetworkRequest request(url);
    request.setSslConfiguration(sslConfig);
    request.setRawHeader("X-Remote-Ultra-Session", token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    // Otherwise Qt answers a host that asks for NTLM with the credentials of the Windows user
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(timeoutMs); // restarts while bytes flow
#else
    Q_UNUSED(timeoutMs);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif

    // By default no idle connections, as in NvHTTP: a POST could pick one that the host is closing
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, idleSeconds > 0 ? idleSeconds : -1);
#elif QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, idleSeconds);
#else
    Q_UNUSED(idleSeconds);
#endif
    return request;
}
