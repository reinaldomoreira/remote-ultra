#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QSslCertificate>
#include <QUrl>

#include <functional>

// Talks to the host on this computer through the API of its web page.
// The host says in a file where it listens and with which certificate. This app shows who it is with a key that exists only
// in its memory: the host knows the hash, which takes the rights over the host's files to write (see HostControl::allow).
class HostLink : public QObject
{
    Q_OBJECT

public:
    explicit HostLink(const QString& dataDir, QObject* parent = nullptr);

    // SHA-256 of the key, in hex
    QByteArray keyHash() const;

    // status 0: no answer, or another certificate, and then the key was not sent
    void request(const QByteArray& verb, const QString& path, const QJsonObject& body,
                 std::function<void(int status, const QJsonObject& answer)> done);

    // Empty if the host never ran
    QUrl webPage() const;

private:
    struct Address
    {
        QUrl url;
        QSslCertificate certificate;
    };

    // Read each time: the host writes the file whenever it starts
    Address address() const;

    const QString m_DataDir;
    QByteArray m_Key; // never in a log, a setting or a file
};
