#include "hostlink.h"
#include "backend/nvhttp.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QSslConfiguration>
#include <QTimer>

#define READ_TIMEOUT_MS 5000
// The host answers a PIN only once the other device did
#define CHANGE_TIMEOUT_MS 60000

HostLink::HostLink(const QString& dataDir, QObject* parent)
    : QObject(parent),
      m_DataDir(dataDir)
{
    quint32 random[8]; // 32 bytes
    QRandomGenerator::system()->fillRange(random);
    m_Key = QByteArray(reinterpret_cast<const char*>(random), sizeof(random)).toHex();
}

QByteArray HostLink::keyHash() const
{
    return QCryptographicHash::hash(m_Key, QCryptographicHash::Sha256).toHex();
}

HostLink::Address HostLink::address() const
{
    QFile file(m_DataDir + "/app_link.json");
    if (m_DataDir.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        return Address();
    }
    const QJsonObject link = QJsonDocument::fromJson(file.readAll()).object();
    const QUrl url(link["url"].toString(), QUrl::StrictMode);
    const QSslCertificate certificate(link["certificate"].toString().toLatin1());
    // Without TLS or a certificate anyone could get the key
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || certificate.isNull()) {
        return Address();
    }
    return Address { url, certificate };
}

QUrl HostLink::webPage() const
{
    return address().url;
}

void HostLink::request(const QByteArray& verb, const QString& path, const QJsonObject& body,
                       std::function<void(int status, const QJsonObject& answer)> done)
{
    const Address host = address();
    if (host.certificate.isNull()) {
        QTimer::singleShot(0, this, [done = std::move(done)] { done(0, {}); });
        return;
    }

    QUrl url = host.url;
    url.setPath(path);
    QNetworkRequest request(url);
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    tls.setCaCertificates({ host.certificate });
    request.setSslConfiguration(tls);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
    request.setTransferTimeout(verb == "GET" ? READ_TIMEOUT_MS : CHANGE_TIMEOUT_MS);
    request.setRawHeader("Authorization", "Bearer " + m_Key);

    // One per request, so that none goes over a connection that another one opened: pinServerCert() checks only new ones
    auto nam = new QNetworkAccessManager(this);
    nam->setProxy(QNetworkProxy::NoProxy);
    QNetworkReply* reply;
    if (verb == "GET") {
        reply = nam->get(request);
    }
    else {
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        reply = nam->sendCustomRequest(request, verb, QJsonDocument(body).toJson(QJsonDocument::Compact));
    }
    NvHTTP::pinServerCert(reply, host.certificate);
    connect(reply, &QNetworkReply::finished, this, [nam, reply, done = std::move(done)] {
        nam->deleteLater(); // and the reply with it
        // An answer that was cut off has a status too
        const bool complete = reply->error() != QNetworkReply::OperationCanceledError;
        done(complete ? reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0,
             QJsonDocument::fromJson(reply->readAll()).object());
    });
}
