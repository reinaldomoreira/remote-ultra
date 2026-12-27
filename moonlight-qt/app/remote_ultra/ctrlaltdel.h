#pragma once

#include <QSslCertificate>
#include <QSslConfiguration>
#include <QUrl>

#include <functional>

// Ctrl+Alt+Del on a Windows host, which no client can send as keys.
namespace CtrlAltDel
{
    // Whether the menu has it. supported: what the host said last. access: NvComputer::remoteUltraAccess.
    bool isOffered(bool supported, const QString& access);

    // Asks the host to press it, without waiting. failed: called on another thread if it did not.
    // rikey: the 16 bytes of the stream's remote input key.
    void send(const QUrl& hostUrl, const QSslConfiguration& sslConfig, const QSslCertificate& serverCert,
              const QByteArray& rikey, std::function<void()> failed);
}
