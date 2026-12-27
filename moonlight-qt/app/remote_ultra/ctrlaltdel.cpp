#include "ctrlaltdel.h"
#include "backend/nvhttp.h"
#include "clipboardworker.h"
#include "hostrequest.h"

#include <QDebug>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QThreadPool>

#define TIMEOUT_MS 5000

bool CtrlAltDel::isOffered(bool supported, const QString& access)
{
    return supported && access.isEmpty();
}

void CtrlAltDel::send(const QUrl& hostUrl, const QSslConfiguration& sslConfig, const QSslCertificate& serverCert,
                      const QByteArray& rikey, std::function<void()> failed)
{
    // Qt's events don't run on the main thread during a stream
    QThreadPool::globalInstance()->start([=]() {
        QUrl url(hostUrl);
        url.setPath("/remote-ultra/ctrl-alt-del");
        QNetworkAccessManager nam;
        nam.setProxy(QNetworkProxy::NoProxy);
        QEventLoop loop;
        // Not post(), which wants a content type
        QNetworkReply* reply = nam.sendCustomRequest(
            HostRequest::create(url, sslConfig, ClipboardData::sessionToken(rikey), TIMEOUT_MS), "POST", QByteArray());
        NvHTTP::pinServerCert(reply, serverCert);
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 204) {
            qWarning() << "The host did not press Ctrl+Alt+Del:" << status << reply->errorString();
            failed();
        }
    });
}
